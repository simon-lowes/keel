#include "PluginEditor.h"

#include "DeliverySpec.h"
#include "Parameters.h"
#include "PluginProcessor.h"
#include "Styles.h"

namespace keel
{
    namespace
    {
        const juce::String defaultHelp = "Point at any control to see what it does.";
        constexpr float truePeakWarningDb = -0.95f;
        constexpr float inactiveAlpha = 0.45f;

        void setDimmed (juce::Component& component, bool dim)
        {
            const float target = dim ? inactiveAlpha : 1.0f;
            if (std::abs (component.getAlpha() - target) > 0.01f)
                component.setAlpha (target);
        }

        void setDoubleClickDefault (juce::Slider& slider, juce::AudioProcessorValueTreeState& parameters, const char* id)
        {
            if (auto* parameter = parameters.getParameter (id))
                slider.setDoubleClickReturnValue (true, static_cast<double> (parameter->convertFrom0to1 (parameter->getDefaultValue())));
        }

        juce::String formatDb (float value, const char* unit)
        {
            return value <= -99.0f ? juce::String ("--") : juce::String (value, 1) + " " + unit;
        }

        /** A spec figure: whole numbers bare (-23), others to 0.1 (-14.5, a Custom target). */
        juce::String figure (double db)
        {
            return juce::String (db, std::abs (db - std::round (db)) < 0.05 ? 0 : 1);
        }

        /** One line: how the master stands against a delivery spec (DeliverySpec.h). */
        juce::String deliveryLine (const DeliverySpec& spec, float integrated, float truePeak, bool& complies)
        {
            const auto lufs = integrated <= -99.0f ? -std::numeric_limits<double>::infinity() : static_cast<double> (integrated);
            const auto peak = truePeak <= -99.0f ? -std::numeric_limits<double>::infinity() : static_cast<double> (truePeak);
            const auto v = delivery::check (spec, lufs, peak);
            complies = v.complies();

            juce::String line (spec.name);
            line << ": ";
            juce::StringArray parts;
            using L = delivery::Loudness;
            switch (v.loudness)
            {
                case L::noReading: parts.add ("waiting for loudness"); break;
                case L::tooQuiet: parts.add (juce::String (-v.offsetLu, 1) + " LU below " + figure (spec.referenceLufs) + " LUFS"); break;
                case L::tooLoud: parts.add (juce::String (v.offsetLu, 1) + " LU above " + figure (spec.referenceLufs) + " LUFS"); break;
                case L::within: break;
                case L::notChecked:
                    parts.add (v.offsetLu > 0.0 ? "turned down " + juce::String (v.offsetLu, 1) + " dB"
                                                : "plays at its own level, " + juce::String (-v.offsetLu, 1) + " LU under");
                    break;
            }
            if (! v.truePeakOk)
                parts.add ("true peak " + juce::String (-v.truePeakMarginDb, 1) + " dB over " + figure (v.truePeakLimitDb) + " dBTP");
            if (complies)
                parts.insert (0, "complies");
            line << parts.joinIntoString ("; ");
            return line;
        }
    }

    //==============================================================================
    void GainReductionHistory::push (float reductionDb)
    {
        values[static_cast<std::size_t> (next)] = juce::jmax (0.0f, reductionDb);
        next = (next + 1) % length;
        repaint();
    }

    float GainReductionHistory::scaleDb() const noexcept
    {
        const float deepest = *std::max_element (values.begin(), values.end());
        float scale = 6.0f;
        while (scale < deepest && scale < 48.0f)
            scale *= 2.0f;
        return scale;
    }

    void GainReductionHistory::paint (juce::Graphics& g)
    {
        const auto bounds = getLocalBounds().toFloat();
        g.setColour (colours::panel);
        g.fillRoundedRectangle (bounds, 4.0f);

        const float scale = scaleDb();
        const auto plot = bounds.reduced (6.0f, 4.0f).withTrimmedLeft (28.0f);

        g.setFont (juce::FontOptions (10.5f));
        for (int step = 0; step <= 2; ++step)
        {
            const float db = scale * static_cast<float> (step) / 2.0f;
            const float y = plot.getY() + plot.getHeight() * static_cast<float> (step) / 2.0f;
            g.setColour (colours::outline);
            g.drawHorizontalLine (juce::roundToInt (y), plot.getX(), plot.getRight());
            g.setColour (colours::dimText);
            g.drawText (step == 0 ? juce::String ("0") : "-" + juce::String (juce::roundToInt (db)), juce::Rectangle<float> (bounds.getX() + 2.0f, y - 7.0f, 30.0f, 14.0f),
                        juce::Justification::centredLeft);
        }

        juce::Path area;
        area.startNewSubPath (plot.getX(), plot.getY());
        for (int i = 0; i < length; ++i)
        {
            const float v = values[static_cast<std::size_t> ((next + i) % length)];
            const float x = plot.getX() + plot.getWidth() * static_cast<float> (i) / static_cast<float> (length - 1);
            area.lineTo (x, plot.getY() + plot.getHeight() * juce::jmin (1.0f, v / scale));
        }
        area.lineTo (plot.getRight(), plot.getY());
        area.closeSubPath();
        g.setColour (colours::reduction.withAlpha (0.35f));
        g.fillPath (area);
        g.setColour (colours::reduction);
        g.strokePath (area, juce::PathStrokeType (1.2f));
    }

    //==============================================================================
    juce::String KeelEditor::explanationFor (const juce::String& id)
    {
        static const std::map<juce::String, juce::String> text {
            { ids::input, "Input: drives the master into the limiter. More input, more loudness and more limiting." },
            { ids::ceiling, "Ceiling: the highest level the output can ever reach. Guaranteed, and checked by tests." },
            { ids::truePeak, "True peak: also keeps the peaks between samples under the ceiling, as converters and codecs see them." },
            { ids::truePeakGrid, "True-peak detection: how finely peaks between samples are found. 8x is accurate to about 0.2 dB." },
            { ids::oversampling, "Oversampling: runs the limiter at a higher rate for cleaner peaks and less aliasing, at more latency." },
            { ids::punchDensity, "Punch / Density: left lets hits stand out; right keeps the level up between them. Moves the timing controls." },
            { ids::lowEndStability, "Low-end Stability: up keeps bass steady, clean and centred; down lets bass push the limiter." },
            { ids::edge, "Edge: up hands more peaks to a hard clipper for a forward, brighter edge; down is smoother." },
            { ids::lookahead, "Lookahead: how far ahead peaks are seen, and most of the latency. Shorter starts the gain moving later, for less latency and a little more punch; attack can't be longer than it." },
            { ids::attack, "Attack: how gently the gain moves into a peak. Longer is smoother; shorter keeps hits sharper." },
            { ids::hold, "Hold: keeps the gain down a moment after a peak before releasing. Steadies dense material." },
            { ids::release, "Release: how fast the gain recovers after a peak. Faster is louder and denser, slower more open." },
            { ids::releaseAdapt, "Release adapt: long, deep limiting slows the release so sustained passages don't pump." },
            { ids::ride, "Ride: a slow, gentle gain ride takes this share of the work before the peak stage." },
            { ids::lowEndHold, "Low-end hold: holds the gain across a bass cycle so the limiter never bends bass waveforms." },
            { ids::lowBandLink, "Low-band link: keeps the gain linked across channels when bass is present, so the low end stays centred." },
            { ids::lowWeight, "Low detection: how much bass drives the ride. Detection only: the gain still moves the whole signal." },
            { ids::midWeight, "Mid detection: how much the midrange drives the ride. Detection only, never an EQ." },
            { ids::highWeight, "High detection: how much the top end drives the ride. Detection only, never an EQ." },
            { ids::stereoLink, "Stereo link: 100% moves both channels together; lower lets each limit more on its own." },
            { ids::steadyLink, "Steady link: below 100% stereo link, shares only the slow part of the gain, so a louder channel doesn't pull the image while each peak still stays in its own channel. 0% is how earlier sessions played." },
            { ids::msLink, "M/S link: how much the side signal counts when the ride decides how loud it is." },
            { ids::clipBalance, "Clip balance: how much of the peak reduction an anti-aliased clipper takes before the limiter." },
            { ids::clipKnee, "Clip knee: how gently the clipper bends into its threshold. 0% hard, 100% softest." },
            { ids::listen, "Listen: Output is the master; Compare is the input at the same loudness; Delta is what's taken away." },
            { ids::preview, "Streaming preview: plays the master as services normalise it. The meters still show the real master." },
            { ids::previewTarget, "Preview target: the loudness the preview normalises to." },
            { ids::dither, "Dither: reduces to a word length with TPDF dither, for 16- or 24-bit masters. Use it once, last." },
            { ids::finePeaks, "Fine peaks: also catches the crest between samples, so steady high frequencies don't make the gain wobble." },
            { ids::tightTruePeak, "Tight: with true peak on, bounds the peak between grid points instead of keeping a safety gap, so the master comes within about 0.01 dB of the ceiling." },
            { ids::dcFilter, "DC filter: removes any DC offset before limiting, so both halves of the wave reach the ceiling alike. Leaves everything from 20 Hz up within 0.02 dB." },
            { ids::exactClip, "Exact clip: works out the clipper's anti-aliasing exactly at every oversampling setting, so at 8x and 16x it aliases up to 25 dB less. Off keeps earlier sessions exactly as they were." },
            { ids::keyInput, "Key input: the limiter also listens to the side-chain input and turns the master down when the key goes over the ceiling. Never turns it up; the ceiling still holds. Route a signal to Keel's side-chain in your host." },
            { ids::keyGain, "Key gain: how loud the key counts. Up makes the key pull the master down sooner; down makes it count less." },
            { ids::keyLowEnd, "Key low end: with a key, the low-end hold times itself from the key's bass, not this track's. Two instances keyed by the same mix then hold alike and keep their balance. Off keeps earlier sessions exactly as they were." },
            { ids::aim, "Aim: moves Input until the master's integrated loudness reaches the target, then holds. Play the whole song (Reset the meters first to aim from the start); it never moves anything but Input." },
            { ids::aimTarget, "Aim target: the integrated loudness Aim steers the master to, in LUFS." },
            { ids::codecPreview, "Codec preview: plays the master encoded and decoded, a quarter of a second late, and reads its true peak. Never in a bounce." },
            { ids::deliveryCheck, "Delivery check: compares integrated loudness and true peak with a broadcast or streaming spec. Never changes the sound." },
            { ids::deliveryTarget, "Custom target: the integrated loudness your delivery asks for, in LUFS." },
            { ids::deliveryTolerance, "Custom tolerance: how far either side of the target still complies, in LU. 0 means the target exactly, as displayed." },
            { ids::deliveryPeak, "Custom true peak: the highest true peak your delivery allows, in dBTP." },
            { ids::ditherShaping, "Shaped: moves the dither's hiss away from the frequencies hearing is most sensitive to." },
            { ids::ditherShape, "Shape: Gentle tilts the hiss up a little; Hearing follows the threshold of hearing, about 4 dB quieter by ITU-R 468 at 44.1 kHz, with more energy above 15 kHz." },
            { "style", "Style: a starting point that sets the detailed controls. Macros and the Advanced panel adjust from there." },
            { "latency", "Latency: exactly what Keel reports to your host for these settings. The ride stage adds none." },
            { "history", "Gain reduction over the last ten seconds." },
            { "reset", "Reset: clears integrated loudness, loudness range, true-peak hold and overall distortion." },
            { "cost", "Gained: short-term loudness out minus in. Distortion: what a fixed gain can't explain (gain moving within 100 ms, clipping), "
                      "against the input, last 400 ms; Overall: since Reset. Never changes the sound." },
        };

        const auto found = text.find (id);
        return found != text.end() ? found->second : juce::String();
    }

    KeelEditor::KeelEditor (KeelProcessor& p)
        : processor (p)
    {
        setWantsKeyboardFocus (true); // a click on the background takes the undo keys

        // Main controls and macros.
        addKnob (ids::input, "Input", false);
        addKnob (ids::ceiling, "Ceiling", false);
        addKnob (ids::punchDensity, "Punch / Density", false);
        addKnob (ids::lowEndStability, "Low-end Stability", false);
        addKnob (ids::edge, "Edge", false);

        // Advanced, in display order.
        for (const auto& [id, name] : std::initializer_list<std::pair<const char*, const char*>> {
                 { ids::lookahead, "Lookahead" }, { ids::attack, "Attack" }, { ids::hold, "Hold" }, { ids::release, "Release" },
                 { ids::releaseAdapt, "Release Adapt" }, { ids::ride, "Ride" },
                 { ids::clipBalance, "Clip Balance" }, { ids::clipKnee, "Clip Knee" },
                 { ids::lowEndHold, "Low-end Hold" }, { ids::lowBandLink, "Low-band Link" },
                 { ids::lowWeight, "Low" }, { ids::midWeight, "Mid" }, { ids::highWeight, "High" },
                 { ids::stereoLink, "Stereo Link" }, { ids::steadyLink, "Steady Link" }, { ids::msLink, "M/S Link" },
                 { ids::keyGain, "Key Gain" } })
            addKnob (id, name, true);

        addAndMakeVisible (truePeak);
        truePeakAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.parameters, ids::truePeak, truePeak);
        truePeak.getProperties().set (helpProperty, explanationFor (ids::truePeak));
        controls[ids::truePeak] = &truePeak;

        addAndMakeVisible (finePeaks);
        finePeaksAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.parameters, ids::finePeaks, finePeaks);
        finePeaks.getProperties().set (helpProperty, explanationFor (ids::finePeaks));
        controls[ids::finePeaks] = &finePeaks;

        addAndMakeVisible (tightTruePeak);
        tightAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.parameters, ids::tightTruePeak, tightTruePeak);
        tightTruePeak.getProperties().set (helpProperty, explanationFor (ids::tightTruePeak));
        controls[ids::tightTruePeak] = &tightTruePeak;

        addAndMakeVisible (dcFilter);
        dcFilterAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.parameters, ids::dcFilter, dcFilter);
        dcFilter.getProperties().set (helpProperty, explanationFor (ids::dcFilter));
        controls[ids::dcFilter] = &dcFilter;

        addChildComponent (exactClip); // in the Advanced panel's Clipper group
        exactClipAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.parameters, ids::exactClip, exactClip);
        exactClip.getProperties().set (helpProperty, explanationFor (ids::exactClip));
        controls[ids::exactClip] = &exactClip;

        addChildComponent (keyInput);
        keyInputAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.parameters, ids::keyInput, keyInput);
        keyInput.getProperties().set (helpProperty, explanationFor (ids::keyInput));
        controls[ids::keyInput] = &keyInput;

        addChildComponent (keyLowEnd); // in the Advanced panel's Low End group
        keyLowEndAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.parameters, ids::keyLowEnd, keyLowEnd);
        keyLowEnd.getProperties().set (helpProperty, explanationFor (ids::keyLowEnd));
        controls[ids::keyLowEnd] = &keyLowEnd;

        addAndMakeVisible (aim);
        aimAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.parameters, ids::aim, aim);
        aim.getProperties().set (helpProperty, explanationFor (ids::aim));
        controls[ids::aim] = &aim;

        addAndMakeVisible (aimTarget);
        aimTarget.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 0, 0);
        aimTarget.setColour (juce::Slider::trackColourId, colours::accent.withAlpha (0.22f));
        aimTarget.setColour (juce::Slider::backgroundColourId, colours::panel);
        aimTarget.setColour (juce::Slider::textBoxOutlineColourId, colours::outline);
        aimTarget.setColour (juce::Slider::textBoxTextColourId, colours::text);
        aimTargetAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.parameters, ids::aimTarget, aimTarget);
        setDoubleClickDefault (aimTarget, processor.parameters, ids::aimTarget);
        aimTarget.textFromValueFunction = [] (double v) { return juce::String (v, 1) + " LUFS"; };
        aimTarget.valueFromTextFunction = [] (const juce::String& t) { return t.retainCharacters ("-0123456789.").getDoubleValue(); };
        aimTarget.updateText();
        aimTarget.getProperties().set (helpProperty, explanationFor (ids::aimTarget));
        controls[ids::aimTarget] = &aimTarget;

        addCombo (oversampling, ids::oversampling, oversamplingAttachment);
        addCombo (truePeakGrid, ids::truePeakGrid, gridAttachment);
        addCombo (preview, ids::preview, previewAttachment);
        addCombo (dither, ids::dither, ditherAttachment);
        addCombo (ditherShape, ids::ditherShape, ditherShapeAttachment);
        addCombo (deliveryCheck, ids::deliveryCheck, deliveryAttachment);
        addCombo (codecPreview, ids::codecPreview, codecAttachment);

        {
            const char* customIds[] = { ids::deliveryTarget, ids::deliveryTolerance, ids::deliveryPeak };
            for (std::size_t i = 0; i < customDelivery.size(); ++i)
            {
                auto& slider = customDelivery[i];
                addChildComponent (slider);
                slider.setSliderStyle (juce::Slider::LinearBar);
                slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 0, 0);
                // A faint fill, so the value stays readable over it.
                slider.setColour (juce::Slider::trackColourId, colours::accent.withAlpha (0.22f));
                slider.setColour (juce::Slider::backgroundColourId, colours::panel);
                slider.setColour (juce::Slider::textBoxOutlineColourId, colours::outline);
                slider.setColour (juce::Slider::textBoxTextColourId, colours::text);
                customDeliveryAttachments[i] = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.parameters, customIds[i], slider);
                setDoubleClickDefault (slider, processor.parameters, customIds[i]);
                const juce::String prefix = i == 1 ? juce::String (juce::CharPointer_UTF8 ("\xc2\xb1")) : juce::String();
                const juce::String unit = i == 0 ? " LUFS" : (i == 1 ? " LU" : " dBTP");
                slider.textFromValueFunction = [prefix, unit] (double v) { return prefix + juce::String (v, 1) + unit; };
                slider.valueFromTextFunction = [] (const juce::String& t) { return t.retainCharacters ("-0123456789.").getDoubleValue(); };
                slider.updateText();
                slider.getProperties().set (helpProperty, explanationFor (customIds[i]));
                controls[customIds[i]] = &slider;
            }
        }

        addAndMakeVisible (ditherShaping);
        shapingAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (processor.parameters, ids::ditherShaping, ditherShaping);
        ditherShaping.getProperties().set (helpProperty, explanationFor (ids::ditherShaping));
        controls[ids::ditherShaping] = &ditherShaping;

        addAndMakeVisible (style);
        int styleId = 1;
        for (const auto& s : styles())
            style.addItem (s.name, styleId++);
        style.setTextWhenNothingSelected ("Custom");
        style.getProperties().set (helpProperty, explanationFor ("style"));
        style.onChange = [this]
        {
            const int index = style.getSelectedItemIndex();
            if (index >= 0 && matchingStyle (processor.parameters) != styles()[static_cast<std::size_t> (index)].name)
            {
                const SettingsHistory::Group oneStep (processor.settingsHistory);
                applyStyle (styles()[static_cast<std::size_t> (index)], processor.parameters);
            }
            updateStyleBox();
        };
        addAndMakeVisible (presetButton);
        presetButton.getProperties().set (helpProperty, "Presets: save every setting under a name, and load it in any session. Listening and the Delivery Check aren't part of it.");
        presetButton.onClick = [this] { showPresetMenu(); };
        addChildComponent (presetName);
        presetName.setFont (juce::FontOptions (14.0f));
        presetName.setInputRestrictions (80);
        presetName.setTextToShowWhenEmpty ("Name, then Enter (Esc cancels)", colours::dimText);
        presetName.setColour (juce::TextEditor::backgroundColourId, colours::panel);
        presetName.setColour (juce::TextEditor::textColourId, colours::text);
        presetName.setColour (juce::TextEditor::outlineColourId, colours::outline);
        presetName.setColour (juce::TextEditor::focusedOutlineColourId, colours::accent);
        presetName.onReturnKey = [this] { finishNamingPreset (true); };
        presetName.onEscapeKey = [this] { finishNamingPreset (false); };
        presetName.onTextChange = [this] { replaceName.clear(); };

        addAndMakeVisible (styleExplanation);
        styleExplanation.setColour (juce::Label::textColourId, colours::dimText);
        styleExplanation.setFont (juce::FontOptions (12.0f));
        styleExplanation.setMinimumHorizontalScale (0.8f);
        styleExplanation.setJustificationType (juce::Justification::centredLeft);

        addChildComponent (previewTarget);
        previewTarget.setTextBoxStyle (juce::Slider::TextBoxRight, false, 64, 20);
        previewTargetAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.parameters, ids::previewTarget, previewTarget);
        setDoubleClickDefault (previewTarget, processor.parameters, ids::previewTarget);
        previewTarget.getProperties().set (helpProperty, explanationFor (ids::previewTarget));
        controls[ids::previewTarget] = &previewTarget;

        for (int mode = 0; mode < 3; ++mode)
        {
            auto& button = listenButtons[static_cast<std::size_t> (mode)];
            addAndMakeVisible (button);
            button.setClickingTogglesState (false);
            button.setConnectedEdges ((mode > 0 ? juce::Button::ConnectedOnLeft : 0) | (mode < 2 ? juce::Button::ConnectedOnRight : 0));
            button.getProperties().set (helpProperty, explanationFor (ids::listen));
            button.onClick = [this, mode] { setListenMode (mode); };
        }
        controls[ids::listen] = &listenButtons[0];

        addAndMakeVisible (advancedButton);
        advancedButton.setClickingTogglesState (true);
        advancedButton.getProperties().set (helpProperty, "Advanced: every detailed control. Gold arcs show where the macros have moved them.");
        advancedButton.onClick = [this] { setAdvancedVisible (advancedButton.getToggleState()); };

        for (int set = 0; set < 2; ++set)
        {
            auto& button = setButtons[static_cast<std::size_t> (set)];
            addAndMakeVisible (button);
            button.setConnectedEdges (set == 0 ? juce::Button::ConnectedOnRight : juce::Button::ConnectedOnLeft);
            button.getProperties().set (helpProperty, "A and B: two sets of settings to switch between. Listening and the Delivery Check stay put.");
            button.onClick = [this, set] { processor.settingsHistory.chooseSet (set); timerCallback(); };
        }
        addAndMakeVisible (copyButton);
        copyButton.getProperties().set (helpProperty, "Copy: makes the other set of settings (A or B) the same as the one playing.");
        copyButton.onClick = [this] { processor.settingsHistory.copyToOther(); };
        addAndMakeVisible (undoButton);
        undoButton.getProperties().set (helpProperty, "Undo: takes back your last change. Automation and Aim's own moves aren't steps.");
        undoButton.onClick = [this] { processor.settingsHistory.undo(); timerCallback(); };
        addAndMakeVisible (redoButton);
        redoButton.getProperties().set (helpProperty, "Redo: puts back the last change you undid.");
        redoButton.onClick = [this] { processor.settingsHistory.redo(); timerCallback(); };

        addAndMakeVisible (resetButton);
        resetButton.getProperties().set (helpProperty, explanationFor ("reset"));
        resetButton.onClick = [this] { processor.resetMeters(); };

        for (auto* label : { &latency, &listenStatus, &warning, &help })
            addAndMakeVisible (*label);
        latency.setJustificationType (juce::Justification::centredLeft);
        latency.setColour (juce::Label::textColourId, colours::dimText);
        latency.getProperties().set (helpProperty, explanationFor ("latency"));
        listenStatus.setColour (juce::Label::textColourId, colours::accent);
        warning.setColour (juce::Label::textColourId, colours::warning);
        help.setColour (juce::Label::textColourId, colours::dimText);
        help.setText (defaultHelp, juce::dontSendNotification);

        addAndMakeVisible (grHistory);
        grHistory.getProperties().set (helpProperty, explanationFor ("history"));

        // The painted Gained and Distortion readouts explain themselves on hover.
        addAndMakeVisible (costHover);
        costHover.getProperties().set (helpProperty, explanationFor ("cost"));

        // What a screen reader says: the parameter's name, its value, then the explanation.
        for (const auto& [id, control] : controls)
            if (id != ids::listen) // three buttons, named by their text
                if (const auto* parameter = processor.parameters.getParameter (id))
                {
                    control->setTitle (parameter->getName (128));
                    control->setHelpText (explanationFor (id));
                }
        style.setTitle ("Style");
        style.setHelpText (explanationFor ("style"));
        setButtons[0].setTitle ("Settings A");
        setButtons[1].setTitle ("Settings B");
        copyButton.setTitle ("Copy to the other settings");
        presetName.setTitle ("Preset name");
        resetButton.setTitle ("Reset meters");

        // Set once every child exists, so each takes the look (text boxes copy their colours).
        setLookAndFeel (&lookAndFeel);

        // Hover anywhere: the help bar explains it.
        addMouseListener (this, true);

        setSize (editorWidth, compactHeight);
        timerCallback();
        startTimerHz (30);
    }

    KeelEditor::~KeelEditor()
    {
        stopTimer();
        removeMouseListener (this);
        setLookAndFeel (nullptr);
    }

    KeelEditor::Knob& KeelEditor::addKnob (const char* id, const juce::String& name, bool advanced)
    {
        auto& k = *(knobs[id] = std::make_unique<Knob>());
        k.slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 80, 18);
        k.slider.getProperties().set (helpProperty, explanationFor (id));
        k.attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.parameters, id, k.slider);
        setDoubleClickDefault (k.slider, processor.parameters, id);

        // Readable values with their unit: 1.50 ms, 49.9 ms, 120 ms, -1.00 dB.
        auto* parameter = processor.parameters.getParameter (id);
        const auto unit = parameter->getLabel();
        const bool whole = processor.parameters.getParameterRange (id).interval >= 1.0f;
        k.slider.textFromValueFunction = [unit, whole] (double v)
        {
            const auto magnitude = std::abs (v);
            const int places = whole ? 0 : (magnitude < 9.995 ? 2 : (magnitude < 99.95 ? 1 : 0));
            return juce::String (v, places) + (unit.isEmpty() ? "" : " " + unit);
        };
        k.slider.valueFromTextFunction = [] (const juce::String& text) { return text.getDoubleValue(); };
        k.slider.updateText();
        k.slider.setPopupDisplayEnabled (false, false, nullptr);
        k.label.setText (name, juce::dontSendNotification);
        k.label.setJustificationType (juce::Justification::centred);
        k.label.setColour (juce::Label::textColourId, colours::dimText);
        k.label.setInterceptsMouseClicks (false, false);

        if (advanced)
        {
            addChildComponent (k.slider);
            addChildComponent (k.label);
            advancedIds.push_back (id);
        }
        else
        {
            addAndMakeVisible (k.slider);
            addAndMakeVisible (k.label);
        }
        controls[id] = &k.slider;
        return k;
    }

    void KeelEditor::addCombo (juce::ComboBox& box, const char* id, std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>& attachment)
    {
        addAndMakeVisible (box);
        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (processor.parameters.getParameter (id)))
            box.addItemList (choice->choices, 1);
        attachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (processor.parameters, id, box);
        box.getProperties().set (helpProperty, explanationFor (id));
        controls[id] = &box;
    }

    KeelEditor::Knob* KeelEditor::knob (const juce::String& id)
    {
        const auto found = knobs.find (id);
        return found != knobs.end() ? found->second.get() : nullptr;
    }

    juce::Component* KeelEditor::controlFor (const juce::String& id)
    {
        const auto found = controls.find (id);
        return found != controls.end() ? found->second : nullptr;
    }

    void KeelEditor::setListenMode (int mode)
    {
        if (auto* parameter = processor.parameters.getParameter (ids::listen))
        {
            parameter->beginChangeGesture();
            parameter->setValueNotifyingHost (parameter->convertTo0to1 (static_cast<float> (mode)));
            parameter->endChangeGesture();
        }
        timerCallback();
    }

    void KeelEditor::setAdvancedVisible (bool shouldShow)
    {
        advancedVisible = shouldShow;
        advancedButton.setToggleState (shouldShow, juce::dontSendNotification);
        for (const auto& id : advancedIds)
        {
            knobs[id]->slider.setVisible (shouldShow);
            knobs[id]->label.setVisible (shouldShow);
        }
        keyInput.setVisible (shouldShow);
        exactClip.setVisible (shouldShow);
        keyLowEnd.setVisible (shouldShow);
        setSize (editorWidth, shouldShow ? advancedHeight : compactHeight);
        resized();
        repaint();
    }

    void KeelEditor::mouseEnter (const juce::MouseEvent& event)
    {
        for (auto* c = event.eventComponent; c != nullptr && c != this; c = c->getParentComponent())
            if (const auto* text = c->getProperties().getVarPointer (helpProperty))
            {
                help.setText (text->toString(), juce::dontSendNotification);
                return;
            }
    }

    bool KeelEditor::keyPressed (const juce::KeyPress& key)
    {
        const auto command = juce::ModifierKeys::commandModifier;
        const bool undoKey = key == juce::KeyPress ('z', command, 0);
        const bool redoKey = key == juce::KeyPress ('z', command | juce::ModifierKeys::shiftModifier, 0) || key == juce::KeyPress ('y', command, 0);
        auto& history = processor.settingsHistory;
        // With nothing to undo here, the host may have something.
        if ((undoKey && ! history.canUndo()) || (redoKey && ! history.canRedo()) || ! (undoKey || redoKey))
            return false;
        if (undoKey)
            history.undo();
        else
            history.redo();
        timerCallback();
        return true;
    }

    void KeelEditor::mouseExit (const juce::MouseEvent&)
    {
        help.setText (defaultHelp, juce::dontSendNotification);
    }

    //==============================================================================
    void KeelEditor::updateEffectiveMarkers()
    {
        const auto base = processor.baseSettings();
        const auto effective = processor.effectiveSettings();
        const auto toDb = [] (double w) { return w > 0.0 ? 20.0 * std::log10 (w) : -12.0; };

        const std::pair<const char*, std::pair<double, double>> pairs[] = {
            { ids::attack, { base.attackSeconds * 1000.0, effective.attackSeconds * 1000.0 } },
            { ids::release, { base.releaseSeconds * 1000.0, effective.releaseSeconds * 1000.0 } },
            { ids::releaseAdapt, { base.releaseAdaptivity * 100.0, effective.releaseAdaptivity * 100.0 } },
            { ids::ride, { base.ride * 100.0, effective.ride * 100.0 } },
            { ids::lowEndHold, { base.lowEndHold * 100.0, effective.lowEndHold * 100.0 } },
            { ids::lowBandLink, { base.lowBandLink * 100.0, effective.lowBandLink * 100.0 } },
            { ids::lowWeight, { toDb (base.lowWeight), toDb (effective.lowWeight) } },
            { ids::clipBalance, { base.clipBalance * 100.0, effective.clipBalance * 100.0 } },
            { ids::clipKnee, { base.clipKnee * 100.0, effective.clipKnee * 100.0 } },
        };

        for (const auto& [id, values] : pairs)
        {
            auto& slider = knobs[id]->slider;
            auto& props = slider.getProperties();
            const bool moved = std::abs (values.second - values.first) > 1.0e-6 * juce::jmax (1.0, std::abs (values.first));
            const auto* current = props.getVarPointer (effectiveProperty);

            if (moved)
            {
                const double proportion = slider.valueToProportionOfLength (juce::jlimit (slider.getMinimum(), slider.getMaximum(), values.second));
                if (current == nullptr || std::abs (static_cast<double> (*current) - proportion) > 1.0e-4)
                {
                    props.set (effectiveProperty, proportion);
                    slider.repaint();
                }
            }
            else if (current != nullptr)
            {
                props.remove (effectiveProperty);
                slider.repaint();
            }
        }
    }

    void KeelEditor::updateInactiveControls()
    {
        const bool tpOn = processor.parameters.getRawParameterValue (ids::truePeak)->load() > 0.5f;
        setDimmed (truePeakGrid, ! tpOn);
        setDimmed (tightTruePeak, ! tpOn);

        const bool ditherOn = juce::roundToInt (processor.parameters.getRawParameterValue (ids::dither)->load()) > 0;
        const bool shapedOn = processor.parameters.getRawParameterValue (ids::ditherShaping)->load() > 0.5f;
        setDimmed (ditherShaping, ! ditherOn);
        setDimmed (ditherShape, ! (ditherOn && shapedOn));

        const bool aimOn = processor.parameters.getRawParameterValue (ids::aim)->load() > 0.5f;
        setDimmed (aimTarget, ! aimOn);

        const bool keyOn = processor.parameters.getRawParameterValue (ids::keyInput)->load() > 0.5f;
        setDimmed (knobs[ids::keyGain]->slider, ! keyOn);
        setDimmed (knobs[ids::keyGain]->label, ! keyOn);
        setDimmed (keyLowEnd, ! keyOn);

        const bool unlinked = processor.parameters.getRawParameterValue (ids::stereoLink)->load() < 99.5f;
        setDimmed (knobs[ids::steadyLink]->slider, ! unlinked);
        setDimmed (knobs[ids::steadyLink]->label, ! unlinked);
        setDimmed (knobs[ids::lowBandLink]->slider, ! unlinked);
        setDimmed (knobs[ids::lowBandLink]->label, ! unlinked);
    }

    void KeelEditor::updateStyleBox()
    {
        const auto name = matchingStyle (processor.parameters);
        int index = -1;
        for (std::size_t i = 0; i < styles().size(); ++i)
            if (styles()[i].name == name)
                index = static_cast<int> (i);

        if (style.getSelectedItemIndex() != index)
            style.setSelectedItemIndex (index, juce::dontSendNotification);
        const auto text = index >= 0 ? styles()[static_cast<std::size_t> (index)].explanation
                                     : juce::String ("Custom: your own settings.");
        if (styleExplanation.getText() != text)
            styleExplanation.setText (text, juce::dontSendNotification);
    }

    void KeelEditor::showPresetMenu()
    {
        const auto names = presets.names();
        juce::PopupMenu menu;
        menu.addItem ("Save as...", [this] { beginNamingPreset(); });
        menu.addItem ("Show the presets folder", [this]
        {
            if (presets.getFolder().createDirectory().wasOk())
                presets.getFolder().revealToUser();
        });
        menu.addSeparator();
        if (names.isEmpty())
            menu.addItem ("No presets yet", false, false, nullptr);
        for (const auto& name : names)
            menu.addItem (name, [this, name] { loadPreset (name); });

        // If the interface closes first, no item is called.
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (presetButton).withDeletionCheck (*this));
    }

    void KeelEditor::loadPreset (const juce::String& name)
    {
        if (const auto preset = presets.load (name))
        {
            processor.settingsHistory.applyPreset (*preset);
            help.setText ("Loaded " + name + ".", juce::dontSendNotification);
        }
        else
            help.setText ("Couldn't load " + name + ": the file is missing or damaged.", juce::dontSendNotification);
        timerCallback();
    }

    void KeelEditor::beginNamingPreset()
    {
        replaceName.clear();
        presetName.setText ({}, juce::dontSendNotification);
        styleExplanation.setVisible (false);
        presetName.setVisible (true);
        if (isShowing())
            presetName.grabKeyboardFocus();
    }

    void KeelEditor::finishNamingPreset (bool save)
    {
        if (save)
        {
            const auto name = PresetStore::usableName (presetName.getText());
            if (name.isEmpty())
                return;
            if (presets.exists (name) && replaceName != name)
            {
                replaceName = name;
                help.setText (name + " already exists: press Enter again to replace it.", juce::dontSendNotification);
                return;
            }
            if (! presets.save (name, *processor.settingsHistory.toPreset()))
            {
                help.setText ("Couldn't save to " + presets.getFolder().getFullPathName(), juce::dontSendNotification);
                return;
            }
            help.setText ("Saved " + name + ".", juce::dontSendNotification);
        }
        presetName.setVisible (false);
        styleExplanation.setVisible (true);
    }

    void KeelEditor::timerCallback()
    {
        grHistory.push (processor.meters.takeGainReductionPeak());

        // Key Input on with nothing routed to the side-chain: say so on the switch.
        const juce::String keyText = keyInput.getToggleState() && ! processor.keyConnected.load() ? "KEY: NONE ROUTED" : "KEY INPUT";
        if (keyInput.getButtonText() != keyText)
            keyInput.setButtonText (keyText);

        const int mode = juce::roundToInt (processor.parameters.getRawParameterValue (ids::listen)->load());
        for (int m = 0; m < 3; ++m)
            listenButtons[static_cast<std::size_t> (m)].setToggleState (m == mode, juce::dontSendNotification);

        for (int set = 0; set < 2; ++set)
            setButtons[static_cast<std::size_t> (set)].setToggleState (set == processor.settingsHistory.activeSet(), juce::dontSendNotification);
        undoButton.setEnabled (processor.settingsHistory.canUndo());
        redoButton.setEnabled (processor.settingsHistory.canRedo());

        const int previewChoice = juce::roundToInt (processor.parameters.getRawParameterValue (ids::preview)->load());
        if (previewTarget.isVisible() != (previewChoice == 3))
            previewTarget.setVisible (previewChoice == 3);

        const int samples = processor.currentLatency();
        const double rate = processor.getSampleRate() > 0.0 ? processor.getSampleRate() : 48000.0;
        // The codec preview's reading, beside its box while one is on; otherwise the latency.
        const int codecChoice = juce::roundToInt (processor.parameters.getRawParameterValue (ids::codecPreview)->load());
        const float decoded = processor.meters.codecTruePeak.load();
        const bool over = codecChoice > 0 && decoded > 0.0f; // false for no reading (NaN)
        latency.setColour (juce::Label::textColourId, over ? colours::warning : colours::dimText);
        if (codecChoice > 0)
            latency.setText (std::isnan (decoded) ? juce::String ("Decoded peak --")
                                                  : "Decoded peak " + formatDb (decoded, "dBTP") + (over ? ": will clip" : ""),
                             juce::dontSendNotification);
        else
            latency.setText ("Latency " + juce::String (samples) + " samples (" + juce::String (1000.0 * samples / rate, 2) + " ms)",
                             juce::dontSendNotification);

        juce::String status;
        if (mode == 1)
            status << "Compare: input " << (processor.meters.matchGain.load() >= 0.0f ? "+" : "")
                   << juce::String (processor.meters.matchGain.load(), 1) << " dB to match";
        else if (mode == 2)
            status << "Delta: hearing what's taken away";
        if (previewChoice != 0 && mode != 2)
            status << (status.isEmpty() ? "" : "  |  ") << "Preview " << juce::String (processor.meters.previewGain.load(), 1) << " dB";
        if (processor.parameters.getRawParameterValue (ids::aim)->load() > 0.5f)
        {
            using State = KeelProcessor::AimState;
            const auto state = processor.aimState.load();
            const juce::String gain = juce::String (processor.aimGainDb.load(), 2);
            status << (status.isEmpty() ? "" : "  |  ") << "Aim: "
                   << (state == State::settled ? "on target, Input " + gain + " dB"
                       : state == State::atLimit ? "can't reach, Input at " + gain + " dB"
                                                 : "measuring, Input " + gain + " dB");
        }
        listenStatus.setText (status, juce::dontSendNotification);

        const float tp = processor.meters.truePeak.load();
        // Above -1 dBTP as displayed (a master at a -1 dB ceiling reads -1.0 and is fine).
        const int checkChoice = juce::roundToInt (processor.parameters.getRawParameterValue (ids::deliveryCheck)->load());
        const int customChoice = static_cast<int> (delivery::specs.size()) + 1;
        const bool showCustom = checkChoice == customChoice;
        if (customDelivery[0].isVisible() != showCustom)
        {
            for (auto& slider : customDelivery)
                slider.setVisible (showCustom);
            resized();
        }
        if (checkChoice > 0 && checkChoice <= customChoice)
        {
            // The chosen spec sets the peak limit, so its verdict replaces the generic warning.
            const auto spec = showCustom ? delivery::custom (processor.parameters.getRawParameterValue (ids::deliveryTarget)->load(),
                                                             processor.parameters.getRawParameterValue (ids::deliveryTolerance)->load(),
                                                             processor.parameters.getRawParameterValue (ids::deliveryPeak)->load())
                                         : delivery::specs[static_cast<std::size_t> (checkChoice - 1)];
            bool complies = false;
            const auto line = deliveryLine (spec, processor.meters.integrated.load(), tp, complies);
            warning.setColour (juce::Label::textColourId, complies ? colours::accent : colours::warning);
            warning.setText (line, juce::dontSendNotification);
        }
        else
        {
            warning.setColour (juce::Label::textColourId, colours::warning);
            warning.setText (tp > truePeakWarningDb ? "True peak above -1 dBTP: lossy encoding may clip" : juce::String(), juce::dontSendNotification);
        }

        updateEffectiveMarkers();
        updateInactiveControls();
        updateStyleBox();
        repaint (readoutArea);
    }

    juce::String KeelEditor::buildLabel()
    {
       #ifndef KEEL_VERSION
        #define KEEL_VERSION "0.1.0"
       #endif
       #ifndef KEEL_BUILD_NUMBER
        #define KEEL_BUILD_NUMBER ""
       #endif
       #ifndef KEEL_COMMIT
        #define KEEL_COMMIT ""
       #endif
        juce::String text = "v" + juce::String (KEEL_VERSION);
        const juce::String build (KEEL_BUILD_NUMBER);
        const juce::String commit (KEEL_COMMIT);
        if (build.isNotEmpty())
            text += "  build " + build;
        if (commit.isNotEmpty() && commit != "unknown")
            text += " (" + commit + ")";
        if constexpr (sizeof (void*) == 4)
            text += "  32-bit";
        return text;
    }

    //==============================================================================
    void KeelEditor::paint (juce::Graphics& g)
    {
        g.fillAll (colours::background);

        g.setColour (colours::text);
        g.setFont (juce::FontOptions (20.0f, juce::Font::bold));
        g.drawText ("KEEL", 16, 10, 80, 26, juce::Justification::centredLeft);

        g.setColour (colours::outline);
        g.drawHorizontalLine (46, 0.0f, static_cast<float> (getWidth()));
        g.drawHorizontalLine (getHeight() - 30, 0.0f, static_cast<float> (getWidth()));

        g.setFont (juce::FontOptions (11.5f, juce::Font::bold));
        g.setColour (colours::dimText);
        g.drawText ("STYLE", 16, 225, 40, 14, juce::Justification::centredLeft);
        g.drawText ("METERS", meterArea.getX(), 54, 200, 14, juce::Justification::centredLeft);

        g.setFont (juce::FontOptions (10.5f, juce::Font::bold));
        g.drawText ("OVERSAMPLING", oversampling.getX(), oversampling.getY() - 14, oversampling.getWidth(), 13, juce::Justification::centredLeft);
        g.drawText ("TRUE-PEAK GRID", truePeakGrid.getX(), truePeakGrid.getY() - 14, truePeakGrid.getWidth(), 13, juce::Justification::centredLeft);

        g.setFont (juce::FontOptions (11.5f));
        g.drawText (buildLabel(), getWidth() - 258, getHeight() - 28, 230, 26, juce::Justification::centredRight);

        // Readouts: always the real master, whatever is being listened to. Two columns of five.
        const auto& m = processor.meters;
        const float outShort = m.shortTerm.load(), inShort = m.inputShortTerm.load();
        const juce::String gained = outShort > -70.0f && inShort > -70.0f
                                      ? juce::String (outShort - inShort >= 0.0f ? "+" : "") + juce::String (outShort - inShort, 1) + " LU"
                                      : juce::String ("--");
        auto distortionText = [] (float db)
        {
            if (std::isnan (db))
                return juce::String ("--");
            return db <= -150.0f ? juce::String ("< -150 dB") : juce::String (db, 1) + " dB";
        };
        const std::pair<const char*, juce::String> rows[] = {
            { "Momentary", formatDb (m.momentary.load(), "LUFS") },
            { "Short-term", formatDb (m.shortTerm.load(), "LUFS") },
            { "Integrated", formatDb (m.integrated.load(), "LUFS") },
            { "Range", juce::String (m.loudnessRange.load(), 1) + " LU" },
            { "Input", formatDb (m.inputShortTerm.load(), "LUFS") },
            { "True peak", formatDb (m.truePeak.load(), "dBTP") },
            { "Reduction", juce::String (m.gainReduction.load(), 1) + " dB" },
            { "Gained", gained },
            { "Distortion", distortionText (m.distortion.load()) },
            { "Overall", distortionText (m.distortionOverall.load()) },
        };
        constexpr int truePeakRow = 5;
        g.setFont (juce::FontOptions (13.0f));
        for (int i = 0; i < static_cast<int> (std::size (rows)); ++i)
        {
            const int column = i / readoutRows;
            const int row = i % readoutRows;
            const auto cell = juce::Rectangle<int> (readoutArea.getX() + column * readoutArea.getWidth() / 2, readoutArea.getY() + row * readoutRowHeight,
                                                    readoutArea.getWidth() / 2 - 8, readoutRowHeight);
            g.setColour (colours::dimText);
            g.drawText (rows[i].first, cell, juce::Justification::centredLeft);
            g.setColour (i == truePeakRow && m.truePeak.load() > truePeakWarningDb ? colours::warning : colours::text);
            g.drawText (rows[i].second, cell, juce::Justification::centredRight);
        }

        if (advancedVisible)
        {
            g.setColour (colours::panel);
            g.fillRect (advancedArea);
            g.setFont (juce::FontOptions (11.5f, juce::Font::bold));
            g.setColour (colours::dimText);
            const char* titles[] = { "TIMING", "CLIPPER", "LOW END", "DETECTION AND STEREO" };
            for (std::size_t i = 0; i < std::size (titles); ++i)
                g.drawText (titles[i], groupAreas[i].withHeight (16), juce::Justification::centredLeft);
        }
    }

    void KeelEditor::layoutKnobRow (juce::Rectangle<int> area, const std::vector<juce::String>& ids)
    {
        const int w = area.getWidth() / static_cast<int> (ids.size());
        for (const auto& id : ids)
        {
            auto cell = area.removeFromLeft (w);
            auto& k = *knobs[id];
            k.label.setBounds (cell.removeFromTop (16));
            k.slider.setBounds (cell);
        }
    }

    void KeelEditor::resized()
    {
        // Top bar.
        int x = 110;
        for (auto& button : listenButtons)
        {
            button.setBounds (x, 10, 76, 26);
            x += 76;
        }
        preview.setBounds (x + 14, 10, 116, 26);
        previewTarget.setBounds (x + 136, 10, 148, 26);
        undoButton.setBounds (632, 10, 46, 26);
        redoButton.setBounds (680, 10, 46, 26);
        setButtons[0].setBounds (734, 10, 24, 26);
        setButtons[1].setBounds (758, 10, 24, 26);
        copyButton.setBounds (784, 10, 42, 26);
        advancedButton.setBounds (getWidth() - 110, 10, 94, 26);

        // Main controls.
        layoutKnobRow ({ 16, 56, 240, 136 }, { ids::input, ids::ceiling });
        aim.setBounds (24, 194, 64, 22);
        aimTarget.setBounds (92, 194, 104, 22);
        truePeak.setBounds (276, 62, 150, 24);
        finePeaks.setBounds (438, 62, 108, 24);
        oversampling.setBounds (276, 106, 150, 24);
        dcFilter.setBounds (438, 106, 108, 24);
        truePeakGrid.setBounds (276, 150, 150, 24);
        tightTruePeak.setBounds (438, 150, 108, 24);
        dither.setBounds (276, 184, 124, 24);
        ditherShaping.setBounds (404, 184, 66, 24);
        ditherShape.setBounds (472, 184, 74, 24);
        style.setBounds (58, 220, 118, 24);
        presetButton.setBounds (180, 220, 62, 24);
        styleExplanation.setBounds (248, 220, 296, 24);
        presetName.setBounds (248, 220, 296, 24);
        layoutKnobRow ({ 16, 254, 520, 142 }, { ids::punchDensity, ids::lowEndStability, ids::edge });

        // Meters.
        meterArea = { 556, 54, getWidth() - 572, 340 };
        grHistory.setBounds (meterArea.getX(), 72, meterArea.getWidth(), 124);
        readoutArea = { meterArea.getX(), 204, meterArea.getWidth(), readoutRows * readoutRowHeight };
        // Gained, Distortion and Overall: the right column's last three rows.
        costHover.setBounds (readoutArea.getCentreX(), readoutArea.getY() + 2 * readoutRowHeight, readoutArea.getWidth() / 2, 3 * readoutRowHeight);
        resetButton.setBounds (meterArea.getRight() - 64, 306, 64, 22);
        if (customDelivery[0].isVisible())
        {
            // Custom: a narrower box, then target, tolerance and true-peak limit before Reset.
            deliveryCheck.setBounds (meterArea.getX(), 306, 96, 22);
            const int left = meterArea.getX() + 100, right = meterArea.getRight() - 68;
            const int w = (right - left) / 3;
            for (std::size_t i = 0; i < customDelivery.size(); ++i)
                customDelivery[i].setBounds (left + static_cast<int> (i) * w, 306, w - 4, 22);
        }
        else
            deliveryCheck.setBounds (meterArea.getX(), 306, 140, 22);
        warning.setBounds (meterArea.getX() - 4, 334, meterArea.getWidth(), 20);
        listenStatus.setBounds (meterArea.getX() - 4, 356, meterArea.getWidth(), 20);
        latency.setBounds (meterArea.getX() - 4, 378, meterArea.getWidth() - 120, 20);
        codecPreview.setBounds (meterArea.getRight() - 112, 377, 112, 22);

        // Advanced panel: timing and clipper (eight) above; low end, detection and stereo, and key (nine) below.
        advancedArea = { 0, compactHeight - 30, getWidth(), advancedHeight - compactHeight };
        auto rows = advancedArea.reduced (16, 10);
        auto top = rows.removeFromTop (rows.getHeight() / 2);
        auto bottom = rows;
        const int topCell = top.getWidth() / 8;
        const int cell = bottom.getWidth() / 9;

        groupAreas[0] = top.withWidth (topCell * 6);
        groupAreas[1] = top.withTrimmedLeft (topCell * 6);
        groupAreas[2] = bottom.withWidth (cell * 2);
        groupAreas[3] = bottom.withTrimmedLeft (cell * 2).withWidth (cell * 6);
        groupAreas[4] = bottom.withTrimmedLeft (cell * 8);
        keyInput.setBounds (groupAreas[4].withHeight (16));
        // Beside the CLIPPER title, at the group's right.
        exactClip.setBounds (groupAreas[1].withHeight (16).removeFromRight (96));
        // Beside the LOW END title, at the group's right.
        keyLowEnd.setBounds (groupAreas[2].withHeight (16).removeFromRight (110));

        layoutKnobRow (top.withTrimmedTop (16), { ids::lookahead, ids::attack, ids::hold, ids::release, ids::releaseAdapt, ids::ride, ids::clipBalance, ids::clipKnee });
        layoutKnobRow (bottom.withTrimmedTop (16), { ids::lowEndHold, ids::lowBandLink, ids::lowWeight, ids::midWeight, ids::highWeight, ids::stereoLink, ids::steadyLink, ids::msLink, ids::keyGain });

        help.setBounds (12, getHeight() - 28, getWidth() - 278, 26);
    }
} // namespace keel
