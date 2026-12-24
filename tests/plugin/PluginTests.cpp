#include "DeliverySpec.h"
#include "Parameters.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "Styles.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <numbers>
#include <thread>
#include <vector>

using Catch::Matchers::WithinAbs;

// Exact comparisons are the point here: defaults must be bit-identical.
#if defined(__GNUC__) || defined(__clang__)
    #pragma GCC diagnostic ignored "-Wfloat-equal"
#endif

namespace
{
    constexpr double rate = 48000.0;

    void set (keel::KeelProcessor& p, const char* id, float value)
    {
        auto* parameter = p.parameters.getParameter (id);
        parameter->beginChangeGesture();
        parameter->setValueNotifyingHost (parameter->convertTo0to1 (value));
        parameter->endChangeGesture();
    }

    float value (keel::KeelProcessor& p, const char* id) { return p.parameters.getRawParameterValue (id)->load(); }

    /** Plays a sine through in blocks; returns the peak of the last `measureSeconds`. */
    float play (keel::KeelProcessor& p, double seconds, float amplitude, int blockSize = 512, double measureSeconds = 0.5)
    {
        juce::AudioBuffer<float> buffer (2, blockSize);
        juce::MidiBuffer midi;
        double phase = 0.0;
        float peak = 0.0f;
        const int blocks = static_cast<int> (seconds * rate / blockSize);
        const int measureFrom = blocks - static_cast<int> (measureSeconds * rate / blockSize);

        for (int b = 0; b < blocks; ++b)
        {
            for (int i = 0; i < blockSize; ++i)
            {
                const float v = amplitude * static_cast<float> (std::sin (phase));
                phase += 2.0 * std::numbers::pi * 440.0 / rate;
                buffer.setSample (0, i, v);
                buffer.setSample (1, i, v);
            }
            p.processBlock (buffer, midi);
            if (b >= measureFrom)
                peak = juce::jmax (peak, buffer.getMagnitude (0, blockSize));
        }
        return peak;
    }

    void prepare (keel::KeelProcessor& p, int blockSize = 512)
    {
        p.setPlayConfigDetails (2, 2, rate, blockSize);
        p.prepareToPlay (rate, blockSize);
    }
}

TEST_CASE ("Every parameter has a control in the interface", "[editor]")
{
    keel::KeelProcessor processor;
    keel::KeelEditor editor (processor);

    for (auto* parameter : processor.getParameters())
    {
        const auto id = dynamic_cast<juce::AudioProcessorParameterWithID*> (parameter)->getParameterID();
        INFO (id);
        REQUIRE (editor.controlFor (id) != nullptr);
        CHECK (keel::KeelEditor::explanationFor (id).isNotEmpty());
    }
}

TEST_CASE ("Every control has a name and an explanation for screen readers", "[editor][accessibility]")
{
    keel::KeelProcessor processor;
    keel::KeelEditor editor (processor);

    for (auto* parameter : processor.getParameters())
    {
        const auto id = dynamic_cast<juce::AudioProcessorParameterWithID*> (parameter)->getParameterID();
        if (id == keel::ids::listen)
            continue; // three buttons, each named by its text
        INFO (id);
        auto* control = editor.controlFor (id);
        CHECK (control->getTitle() == parameter->getName (128));
        CHECK (control->getHelpText() == keel::KeelEditor::explanationFor (id));
        CHECK (control->isAccessible());
    }
    CHECK (editor.styleBox().getTitle() == "Style");
    CHECK (editor.setButton (0).getTitle() == "Settings A");
    CHECK (editor.setButton (1).getTitle() == "Settings B");
}

TEST_CASE ("The Advanced panel opens beneath the main controls", "[editor]")
{
    keel::KeelProcessor processor;
    keel::KeelEditor editor (processor);

    CHECK (editor.getWidth() == keel::KeelEditor::editorWidth);
    CHECK (editor.getHeight() == keel::KeelEditor::compactHeight);
    CHECK_FALSE (editor.knob (keel::ids::attack)->slider.isVisible());

    editor.setAdvancedVisible (true);
    CHECK (editor.getHeight() == keel::KeelEditor::advancedHeight);

    // Every visible control lies inside the window, and no two knobs overlap.
    std::vector<juce::Rectangle<int>> placed;
    for (auto* child : editor.getChildren())
    {
        if (! child->isVisible())
            continue;
        INFO (child->getName() << " " << child->getBounds().toString());
        CHECK (editor.getLocalBounds().contains (child->getBounds()));
        if (dynamic_cast<juce::Slider*> (child) != nullptr)
        {
            for (const auto& other : placed)
                CHECK_FALSE (other.intersects (child->getBounds()));
            placed.push_back (child->getBounds());
        }
    }
    CHECK (editor.knob (keel::ids::attack)->slider.isVisible());

    editor.setAdvancedVisible (false);
    CHECK (editor.getHeight() == keel::KeelEditor::compactHeight);
}

TEST_CASE ("Moving a macro shows where it takes the detailed controls", "[editor]")
{
    keel::KeelProcessor processor;
    keel::KeelEditor editor (processor);
    auto& release = editor.knob (keel::ids::release)->slider;
    auto& clip = editor.knob (keel::ids::clipBalance)->slider;

    auto effective = [] (juce::Slider& s) { return s.getProperties().getVarPointer (keel::effectiveProperty); };

    set (processor, keel::ids::punchDensity, 100.0f);
    editor.setAdvancedVisible (true);
    editor.refresh();

    REQUIRE (effective (release) != nullptr);
    CHECK (static_cast<double> (*effective (release)) < release.valueToProportionOfLength (release.getValue())); // faster
    CHECK (effective (clip) == nullptr); // density doesn't touch the clipper

    set (processor, keel::ids::punchDensity, 0.0f);
    editor.refresh();
    CHECK (effective (release) == nullptr);

    // The DSP uses exactly what the markers show.
    set (processor, keel::ids::edge, 50.0f);
    CHECK (processor.effectiveSettings().clipBalance > processor.baseSettings().clipBalance);
}

TEST_CASE ("Listen buttons switch what you hear and the latency is shown", "[editor]")
{
    keel::KeelProcessor processor;
    prepare (processor);
    keel::KeelEditor editor (processor);

    editor.listenButton (2).onClick(); // as a click does
    editor.refresh();
    CHECK (juce::roundToInt (value (processor, keel::ids::listen)) == 2);
    CHECK (editor.listenButton (2).getToggleState());
    CHECK_FALSE (editor.listenButton (0).getToggleState());

    CHECK (editor.latencyText().contains (juce::String (processor.getLatencySamples()) + " samples"));
    CHECK (processor.currentLatency() == processor.getLatencySamples());
}

TEST_CASE ("Defaults leave the sound exactly as before the macros", "[plugin]")
{
    keel::KeelProcessor processor;
    const auto base = processor.baseSettings();
    const auto effective = processor.effectiveSettings();
    CHECK (base.attackSeconds == effective.attackSeconds);
    CHECK (base.releaseSeconds == effective.releaseSeconds);
    CHECK (base.ride == effective.ride);
    CHECK (base.lowEndHold == effective.lowEndHold);
    CHECK (base.lowWeight == effective.lowWeight);
    CHECK (base.clipBalance == effective.clipBalance);
    CHECK (base.clipKnee == effective.clipKnee);
}

TEST_CASE ("A session saved before M6 loads with neutral macros and the master in Output", "[plugin]")
{
    // An M5 session: every parameter of the day, none of the new ones.
    const char* xml = R"(<Keel>
        <PARAM id="input" value="6.0"/><PARAM id="ceiling" value="-1.0"/><PARAM id="attack" value="2.0"/>
        <PARAM id="release" value="120.0"/><PARAM id="clipBalance" value="40.0"/></Keel>)";

    keel::KeelProcessor processor;
    set (processor, keel::ids::punchDensity, 60.0f); // changed before loading
    set (processor, keel::ids::listen, 2.0f);

    juce::MemoryBlock state;
    juce::AudioProcessor::copyXmlToBinary (*juce::parseXML (xml), state);
    processor.setStateInformation (state.getData(), static_cast<int> (state.getSize()));

    CHECK_THAT (value (processor, keel::ids::release), WithinAbs (120.0, 1.0e-4));
    CHECK (value (processor, keel::ids::punchDensity) == 0.0f);
    CHECK (value (processor, keel::ids::lowEndStability) == 0.0f);
    CHECK (value (processor, keel::ids::edge) == 0.0f);
    CHECK (value (processor, keel::ids::listen) == 0.0f);
    CHECK (value (processor, keel::ids::preview) == 0.0f);
}

TEST_CASE ("Delta is silent when nothing is limited, in every oversampling mode", "[plugin]")
{
    for (float factor : { 0.0f, 2.0f, 4.0f, 5.0f })
    {
        keel::KeelProcessor processor;
        set (processor, keel::ids::oversampling, factor);
        set (processor, keel::ids::listen, 2.0f);
        prepare (processor);
        const float peak = play (processor, 1.0, 0.1f); // -20 dBFS: no gain reduction
        INFO ("oversampling choice " << factor);
        CHECK (juce::Decibels::gainToDecibels (peak, -200.0f) < -100.0f);
    }
}

TEST_CASE ("Compare plays the input at the master's loudness", "[plugin]")
{
    keel::KeelProcessor processor;
    set (processor, keel::ids::input, 12.0f);
    set (processor, keel::ids::listen, 1.0f);
    prepare (processor);
    const float heard = play (processor, 6.0, 0.05f); // 12 dB louder, still under the ceiling
    CHECK_THAT (juce::Decibels::gainToDecibels (heard), WithinAbs (juce::Decibels::gainToDecibels (0.05f * 3.981f), 0.2));
    CHECK_THAT (processor.meters.matchGain.load(), WithinAbs (12.0, 0.2));
}

TEST_CASE ("Large host blocks are processed whole", "[plugin]")
{
    keel::KeelProcessor small, large;
    prepare (small, 256);
    prepare (large, 256); // the host then sends blocks four times bigger than promised
    const float a = play (small, 1.0, 0.9f, 256, 0.25);
    const float b = play (large, 1.0, 0.9f, 1024, 0.25);
    CHECK_THAT (a, WithinAbs (b, 1.0e-6));
    CHECK (b <= juce::Decibels::decibelsToGain (-1.0f) + 1.0e-6f);
}

TEST_CASE ("Interface snapshot (run by hand: writes keel-editor.png)", "[.snapshot]")
{
    keel::KeelProcessor processor;
    set (processor, keel::ids::input, 9.0f);
    set (processor, keel::ids::punchDensity, 40.0f);
    set (processor, keel::ids::edge, 25.0f);
    set (processor, keel::ids::preview, 1.0f);
    set (processor, keel::ids::deliveryCheck, 4.0f); // Spotify
    prepare (processor);
    keel::KeelEditor editor (processor);
    editor.setAdvancedVisible (true);

    juce::AudioBuffer<float> buffer (2, 512);
    juce::MidiBuffer midi;
    juce::Random random (1);
    for (int b = 0; b < 600; ++b)
    {
        const float level = 0.15f + 0.25f * static_cast<float> ((b / 20) % 3);
        for (int i = 0; i < 512; ++i)
            for (int ch = 0; ch < 2; ++ch)
                buffer.setSample (ch, i, level * (random.nextFloat() * 2.0f - 1.0f));
        processor.processBlock (buffer, midi);
        if (b % 2 == 0)
            editor.refresh();
    }

    const auto image = editor.createComponentSnapshot (editor.getLocalBounds(), true, 2.0f);
    juce::File file (juce::File::getCurrentWorkingDirectory().getChildFile ("keel-editor.png"));
    file.deleteFile();
    juce::FileOutputStream stream (file);
    juce::PNGImageFormat().writeImageToStream (image, stream);
}

//==============================================================================
// M7: styles, dither, state.

#include "Styles.h"

TEST_CASE ("Styles stay inside the controls' ranges and each explains itself", "[plugin][styles]")
{
    keel::KeelProcessor processor;
    REQUIRE (keel::styles().size() >= 4);
    for (const auto& style : keel::styles())
    {
        INFO (style.name);
        CHECK (style.explanation.isNotEmpty());
        CHECK (style.values.size() == keel::styleParameterIds().size());
        for (const auto& [id, v] : style.values)
        {
            const auto range = processor.parameters.getParameterRange (id);
            INFO (id);
            CHECK (v >= range.start);
            CHECK (v <= range.end);
        }
    }

    // A fresh instance is the first style, so the default sound has a name.
    CHECK (keel::matchingStyle (processor.parameters) == keel::styles().front().name);
}

TEST_CASE ("Choosing a style sets its controls and the interface shows it", "[plugin][styles]")
{
    keel::KeelProcessor processor;
    keel::KeelEditor editor (processor);
    set (processor, keel::ids::punchDensity, 50.0f);
    set (processor, keel::ids::ceiling, -0.3f);

    editor.refresh();
    CHECK (editor.styleBox().getSelectedItemIndex() == -1); // moved a macro: Custom
    CHECK (editor.styleText().startsWith ("Custom"));

    editor.styleBox().setSelectedItemIndex (2, juce::sendNotificationSync); // as the user picks it
    const auto& punch = keel::styles()[2];
    CHECK (keel::matchingStyle (processor.parameters) == punch.name);
    CHECK (value (processor, keel::ids::punchDensity) == 0.0f); // macros back to neutral
    CHECK_THAT (value (processor, keel::ids::ceiling), WithinAbs (-0.3, 1.0e-4)); // left alone
    editor.refresh();
    CHECK (editor.styleText() == punch.explanation);
}

TEST_CASE ("New styles are appended: earlier ones keep their place and their names", "[plugin][styles]")
{
    const std::vector<juce::String> shipped { "Clear", "Dense", "Punch", "Steady Bass", "Forward", "Wide", "Rounded" };
    REQUIRE (keel::styles().size() >= shipped.size());
    for (std::size_t i = 0; i < shipped.size(); ++i)
        CHECK (keel::styles()[i].name == shipped[i]);

    // Every style is distinct, so the box can always name what's set.
    for (std::size_t i = 0; i < keel::styles().size(); ++i)
        for (std::size_t j = i + 1; j < keel::styles().size(); ++j)
            CHECK (keel::styles()[i].values != keel::styles()[j].values);
}

TEST_CASE ("Rounded hands the peaks to a soft clipper", "[plugin][styles]")
{
    keel::KeelProcessor processor;
    keel::KeelEditor editor (processor);
    editor.styleBox().setSelectedItemIndex (6, juce::sendNotificationSync);
    CHECK (keel::matchingStyle (processor.parameters) == "Rounded");
    CHECK_THAT (value (processor, keel::ids::clipBalance), WithinAbs (75.0, 1.0e-3));
    CHECK_THAT (value (processor, keel::ids::clipKnee), WithinAbs (60.0, 1.0e-3));
    CHECK_THAT (value (processor, keel::ids::release), WithinAbs (50.0, 1.0e-3));
}

TEST_CASE ("Every parameter is automatable and survives save and restore", "[plugin][state]")
{
    keel::KeelProcessor source;
    juce::Random random (42);
    for (auto* parameter : source.getParameters())
    {
        CHECK (parameter->isAutomatable());
        parameter->setValueNotifyingHost (random.nextFloat());
    }

    juce::MemoryBlock state;
    source.getStateInformation (state);

    keel::KeelProcessor restored;
    restored.setStateInformation (state.getData(), static_cast<int> (state.getSize()));

    const auto& a = source.getParameters();
    const auto& b = restored.getParameters();
    REQUIRE (a.size() == b.size());
    for (int i = 0; i < a.size(); ++i)
    {
        INFO (dynamic_cast<juce::AudioProcessorParameterWithID*> (a[i])->getParameterID());
        if (a[i]->isDiscrete())
            CHECK (b[i]->getCurrentValueAsText() == a[i]->getCurrentValueAsText());
        else
            CHECK_THAT (b[i]->getValue(), WithinAbs (a[i]->getValue(), 1.0e-6));
    }

    auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), static_cast<int> (state.getSize()));
    REQUIRE (xml != nullptr);
    CHECK (xml->getIntAttribute ("stateVersion") == keel::KeelProcessor::stateVersion);
}

TEST_CASE ("Dither in the plug-in lands on the 16-bit grid under the ceiling", "[plugin][dither]")
{
    keel::KeelProcessor processor;
    set (processor, keel::ids::dither, 3.0f); // 16-bit
    set (processor, keel::ids::input, 12.0f);
    prepare (processor);
    const float peak = play (processor, 1.0, 0.5f);
    CHECK (peak <= juce::Decibels::decibelsToGain (-1.0f));

    juce::AudioBuffer<float> buffer (2, 512);
    juce::MidiBuffer midi;
    for (int i = 0; i < 512; ++i)
        for (int ch = 0; ch < 2; ++ch)
            buffer.setSample (ch, i, 0.3f * std::sin (0.01f * static_cast<float> (i)));
    processor.processBlock (buffer, midi);
    for (int i = 0; i < 512; ++i)
    {
        const double steps = buffer.getSample (0, i) * 32768.0;
        REQUIRE (std::abs (steps - std::round (steps)) < 1.0e-3);
    }
}

TEST_CASE ("Fine peaks is off by default and in sessions saved before it existed", "[plugin][state]")
{
    keel::KeelProcessor source;
    CHECK (value (source, keel::ids::finePeaks) == 0.0f);

    // A session from before the parameter: its state has no entry for it.
    juce::MemoryBlock state;
    source.getStateInformation (state);
    auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), static_cast<int> (state.getSize()));
    REQUIRE (xml != nullptr);
    int removed = 0;
    for (auto* child = xml->getFirstChildElement(); child != nullptr;)
    {
        auto* next = child->getNextElement();
        if (child->getStringAttribute ("id") == keel::ids::finePeaks)
        {
            xml->removeChildElement (child, true);
            ++removed;
        }
        child = next;
    }
    REQUIRE (removed == 1);
    juce::MemoryBlock old;
    juce::AudioProcessor::copyXmlToBinary (*xml, old);

    keel::KeelProcessor restored;
    set (restored, keel::ids::finePeaks, 1.0f);
    restored.setStateInformation (old.getData(), static_cast<int> (old.getSize()));
    CHECK (value (restored, keel::ids::finePeaks) == 0.0f);
}

TEST_CASE ("Tight true peak is off by default and in sessions saved before it existed", "[plugin][state]")
{
    keel::KeelProcessor source;
    CHECK (value (source, keel::ids::tightTruePeak) == 0.0f);

    // A session from before the parameter: its state has no entry for it.
    juce::MemoryBlock state;
    source.getStateInformation (state);
    auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), static_cast<int> (state.getSize()));
    REQUIRE (xml != nullptr);
    int removed = 0;
    for (auto* child = xml->getFirstChildElement(); child != nullptr;)
    {
        auto* next = child->getNextElement();
        if (child->getStringAttribute ("id") == keel::ids::tightTruePeak)
        {
            xml->removeChildElement (child, true);
            ++removed;
        }
        child = next;
    }
    REQUIRE (removed == 1);
    juce::MemoryBlock old;
    juce::AudioProcessor::copyXmlToBinary (*xml, old);

    keel::KeelProcessor restored;
    set (restored, keel::ids::tightTruePeak, 1.0f);
    restored.setStateInformation (old.getData(), static_cast<int> (old.getSize()));
    CHECK (value (restored, keel::ids::tightTruePeak) == 0.0f);
}

TEST_CASE ("DC filter is off by default and in sessions saved before it existed", "[plugin][state]")
{
    keel::KeelProcessor source;
    CHECK (value (source, keel::ids::dcFilter) == 0.0f);

    // A session from before the parameter: its state has no entry for it.
    juce::MemoryBlock state;
    source.getStateInformation (state);
    auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), static_cast<int> (state.getSize()));
    REQUIRE (xml != nullptr);
    int removed = 0;
    for (auto* child = xml->getFirstChildElement(); child != nullptr;)
    {
        auto* next = child->getNextElement();
        if (child->getStringAttribute ("id") == keel::ids::dcFilter)
        {
            xml->removeChildElement (child, true);
            ++removed;
        }
        child = next;
    }
    REQUIRE (removed == 1);
    juce::MemoryBlock old;
    juce::AudioProcessor::copyXmlToBinary (*xml, old);

    keel::KeelProcessor restored;
    set (restored, keel::ids::dcFilter, 1.0f);
    restored.setStateInformation (old.getData(), static_cast<int> (old.getSize()));
    CHECK (value (restored, keel::ids::dcFilter) == 0.0f);
}

TEST_CASE ("Exact clip is off by default, in sessions saved before it existed, and styles leave it alone", "[plugin][state]")
{
    keel::KeelProcessor source;
    CHECK (value (source, keel::ids::exactClip) == 0.0f);

    // A session from before the parameter: its state has no entry for it.
    juce::MemoryBlock state;
    source.getStateInformation (state);
    auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), static_cast<int> (state.getSize()));
    REQUIRE (xml != nullptr);
    int removed = 0;
    for (auto* child = xml->getFirstChildElement(); child != nullptr;)
    {
        auto* next = child->getNextElement();
        if (child->getStringAttribute ("id") == keel::ids::exactClip)
        {
            xml->removeChildElement (child, true);
            ++removed;
        }
        child = next;
    }
    REQUIRE (removed == 1);
    juce::MemoryBlock old;
    juce::AudioProcessor::copyXmlToBinary (*xml, old);

    keel::KeelProcessor restored;
    set (restored, keel::ids::exactClip, 1.0f);
    restored.setStateInformation (old.getData(), static_cast<int> (old.getSize()));
    CHECK (value (restored, keel::ids::exactClip) == 0.0f);

    // Not part of any style: choosing one keeps the switch where it is.
    set (restored, keel::ids::exactClip, 1.0f);
    for (const auto& style : keel::styles())
    {
        keel::applyStyle (style, restored.parameters);
        CHECK (value (restored, keel::ids::exactClip) == 1.0f);
    }
}

TEST_CASE ("Key Low End is off by default, in sessions saved before it existed, and styles leave it alone", "[plugin][state][key]")
{
    keel::KeelProcessor source;
    CHECK (value (source, keel::ids::keyLowEnd) == 0.0f);

    // A session from before the parameter: its state has no entry for it.
    juce::MemoryBlock state;
    source.getStateInformation (state);
    auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), static_cast<int> (state.getSize()));
    REQUIRE (xml != nullptr);
    int removed = 0;
    for (auto* child = xml->getFirstChildElement(); child != nullptr;)
    {
        auto* next = child->getNextElement();
        if (child->getStringAttribute ("id") == keel::ids::keyLowEnd)
        {
            xml->removeChildElement (child, true);
            ++removed;
        }
        child = next;
    }
    REQUIRE (removed == 1);
    juce::MemoryBlock old;
    juce::AudioProcessor::copyXmlToBinary (*xml, old);

    keel::KeelProcessor restored;
    set (restored, keel::ids::keyLowEnd, 1.0f);
    restored.setStateInformation (old.getData(), static_cast<int> (old.getSize()));
    CHECK (value (restored, keel::ids::keyLowEnd) == 0.0f);

    // Not part of any style: choosing one keeps the switch where it is.
    set (restored, keel::ids::keyLowEnd, 1.0f);
    for (const auto& style : keel::styles())
    {
        keel::applyStyle (style, restored.parameters);
        CHECK (value (restored, keel::ids::keyLowEnd) == 1.0f);
    }
}

TEST_CASE ("Steady Link is 0 % by default, in sessions saved before it existed, and styles leave it alone", "[plugin][state]")
{
    keel::KeelProcessor source;
    CHECK (value (source, keel::ids::steadyLink) == 0.0f);

    // A session from before the parameter: its state has no entry for it.
    juce::MemoryBlock state;
    source.getStateInformation (state);
    auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), static_cast<int> (state.getSize()));
    REQUIRE (xml != nullptr);
    int removed = 0;
    for (auto* child = xml->getFirstChildElement(); child != nullptr;)
    {
        auto* next = child->getNextElement();
        if (child->getStringAttribute ("id") == keel::ids::steadyLink)
        {
            xml->removeChildElement (child, true);
            ++removed;
        }
        child = next;
    }
    REQUIRE (removed == 1);
    juce::MemoryBlock old;
    juce::AudioProcessor::copyXmlToBinary (*xml, old);

    keel::KeelProcessor restored;
    set (restored, keel::ids::steadyLink, 80.0f);
    restored.setStateInformation (old.getData(), static_cast<int> (old.getSize()));
    CHECK (value (restored, keel::ids::steadyLink) == 0.0f);

    // Not part of any style: choosing one keeps it where it is.
    set (restored, keel::ids::steadyLink, 80.0f);
    for (const auto& style : keel::styles())
    {
        keel::applyStyle (style, restored.parameters);
        CHECK (value (restored, keel::ids::steadyLink) == 80.0f);
    }
}

TEST_CASE ("Noise shape is Gentle by default and in sessions saved before it existed", "[plugin][state][dither]")
{
    keel::KeelProcessor source;
    CHECK (value (source, keel::ids::ditherShape) == 0.0f);

    juce::MemoryBlock state;
    source.getStateInformation (state);
    auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), static_cast<int> (state.getSize()));
    REQUIRE (xml != nullptr);
    int removed = 0;
    for (auto* child = xml->getFirstChildElement(); child != nullptr;)
    {
        auto* next = child->getNextElement();
        if (child->getStringAttribute ("id") == keel::ids::ditherShape)
        {
            xml->removeChildElement (child, true);
            ++removed;
        }
        child = next;
    }
    REQUIRE (removed == 1);
    juce::MemoryBlock old;
    juce::AudioProcessor::copyXmlToBinary (*xml, old);

    keel::KeelProcessor restored;
    set (restored, keel::ids::ditherShape, 1.0f);
    restored.setStateInformation (old.getData(), static_cast<int> (old.getSize()));
    CHECK (value (restored, keel::ids::ditherShape) == 0.0f);
}

TEST_CASE ("Hearing-shaped dither in the plug-in lands on the 16-bit grid under the ceiling", "[plugin][dither]")
{
    keel::KeelProcessor processor;
    set (processor, keel::ids::dither, 3.0f); // 16-bit
    set (processor, keel::ids::ditherShaping, 1.0f);
    set (processor, keel::ids::ditherShape, 1.0f); // Hearing
    set (processor, keel::ids::input, 12.0f);
    prepare (processor);
    const float peak = play (processor, 1.0, 0.5f);
    CHECK (peak <= juce::Decibels::decibelsToGain (-1.0f));

    juce::AudioBuffer<float> buffer (2, 512);
    juce::MidiBuffer midi;
    for (int i = 0; i < 512; ++i)
        for (int ch = 0; ch < 2; ++ch)
            buffer.setSample (ch, i, 0.3f * std::sin (0.01f * static_cast<float> (i)));
    processor.processBlock (buffer, midi);
    for (int i = 0; i < 512; ++i)
    {
        const double steps = buffer.getSample (0, i) * 32768.0;
        REQUIRE (std::abs (steps - std::round (steps)) < 1.0e-3);
    }
}

//==============================================================================
// Delivery check: meter-only.

TEST_CASE ("Delivery check is off by default and never changes the audio", "[plugin][delivery]")
{
    keel::KeelProcessor plain, checked;
    CHECK (value (plain, keel::ids::deliveryCheck) == 0.0f);
    set (plain, keel::ids::input, 9.0f);
    set (checked, keel::ids::input, 9.0f);
    set (checked, keel::ids::deliveryCheck, 2.0f); // ATSC A/85
    prepare (plain);
    prepare (checked);

    juce::AudioBuffer<float> a (2, 512), b (2, 512);
    juce::MidiBuffer midi;
    juce::Random random (7);
    for (int block = 0; block < 200; ++block)
    {
        for (int i = 0; i < 512; ++i)
            for (int ch = 0; ch < 2; ++ch)
            {
                const float x = 0.5f * (random.nextFloat() * 2.0f - 1.0f);
                a.setSample (ch, i, x);
                b.setSample (ch, i, x);
            }
        plain.processBlock (a, midi);
        checked.processBlock (b, midi);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 512; ++i)
                REQUIRE (a.getSample (ch, i) == b.getSample (ch, i));
    }
}

TEST_CASE ("Delivery check is saved with the session", "[plugin][delivery][state]")
{
    keel::KeelProcessor source;
    set (source, keel::ids::deliveryCheck, 1.0f); // EBU R 128
    juce::MemoryBlock state;
    source.getStateInformation (state);

    keel::KeelProcessor restored;
    restored.setStateInformation (state.getData(), static_cast<int> (state.getSize()));
    CHECK (value (restored, keel::ids::deliveryCheck) == 1.0f);
}

TEST_CASE ("Delivery check lists every spec in order, then Custom", "[plugin][delivery][state]")
{
    keel::KeelProcessor processor;
    auto* choice = dynamic_cast<juce::AudioParameterChoice*> (processor.parameters.getParameter (keel::ids::deliveryCheck));
    REQUIRE (choice != nullptr);
    REQUIRE (choice->choices.size() == static_cast<int> (keel::delivery::specs.size()) + 2);
    CHECK (choice->choices[0] == "No check");
    CHECK (choice->choices[1] == "EBU R 128");
    CHECK (choice->choices[4] == "Spotify");
    CHECK (choice->choices[5] == "ARIB TR-B32");
    CHECK (choice->choices[6] == "Custom");

    set (processor, keel::ids::deliveryCheck, 5.0f);
    juce::MemoryBlock state;
    processor.getStateInformation (state);
    keel::KeelProcessor restored;
    restored.setStateInformation (state.getData(), static_cast<int> (state.getSize()));
    CHECK (value (restored, keel::ids::deliveryCheck) == 5.0f);
}

TEST_CASE ("Delivery check Custom: defaults, saved with the session, never changes the audio", "[plugin][delivery][state]")
{
    keel::KeelProcessor plain, custom;
    CHECK_THAT (value (plain, keel::ids::deliveryTarget), WithinAbs (-14.0, 1.0e-5)); // a step snap can land an ulp off
    CHECK_THAT (value (plain, keel::ids::deliveryTolerance), WithinAbs (1.0, 1.0e-5));
    CHECK_THAT (value (plain, keel::ids::deliveryPeak), WithinAbs (-1.0, 1.0e-5));

    set (plain, keel::ids::input, 9.0f);
    set (custom, keel::ids::input, 9.0f);
    set (custom, keel::ids::deliveryCheck, 6.0f); // Custom
    set (custom, keel::ids::deliveryTarget, -16.0f);
    set (custom, keel::ids::deliveryTolerance, 0.5f);
    set (custom, keel::ids::deliveryPeak, -1.5f);

    juce::MemoryBlock state;
    custom.getStateInformation (state);
    keel::KeelProcessor restored;
    restored.setStateInformation (state.getData(), static_cast<int> (state.getSize()));
    CHECK (value (restored, keel::ids::deliveryCheck) == 6.0f);
    CHECK_THAT (value (restored, keel::ids::deliveryTarget), WithinAbs (-16.0, 1.0e-5));
    CHECK_THAT (value (restored, keel::ids::deliveryTolerance), WithinAbs (0.5, 1.0e-5));
    CHECK_THAT (value (restored, keel::ids::deliveryPeak), WithinAbs (-1.5, 1.0e-5));

    prepare (plain);
    prepare (custom);
    juce::AudioBuffer<float> a (2, 512), b (2, 512);
    juce::MidiBuffer midi;
    juce::Random random (11);
    for (int block = 0; block < 200; ++block)
    {
        for (int i = 0; i < 512; ++i)
            for (int ch = 0; ch < 2; ++ch)
            {
                const float x = 0.5f * (random.nextFloat() * 2.0f - 1.0f);
                a.setSample (ch, i, x);
                b.setSample (ch, i, x);
            }
        plain.processBlock (a, midi);
        custom.processBlock (b, midi);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 512; ++i)
                REQUIRE (a.getSample (ch, i) == b.getSample (ch, i));
    }
}

TEST_CASE ("Delivery check Custom: its controls appear only when Custom is chosen", "[plugin][delivery][editor]")
{
    keel::KeelProcessor processor;
    prepare (processor);
    keel::KeelEditor editor (processor);
    auto* target = editor.controlFor (keel::ids::deliveryTarget);
    REQUIRE (target != nullptr);
    REQUIRE (editor.controlFor (keel::ids::deliveryTolerance) != nullptr);
    REQUIRE (editor.controlFor (keel::ids::deliveryPeak) != nullptr);
    CHECK_FALSE (target->isVisible());

    set (processor, keel::ids::deliveryCheck, 6.0f);
    editor.refresh();
    CHECK (target->isVisible());
    CHECK (editor.controlFor (keel::ids::deliveryPeak)->isVisible());
    CHECK (target->getWidth() > 40);
    CHECK_FALSE (keel::KeelEditor::explanationFor (keel::ids::deliveryTolerance).isEmpty());

    set (processor, keel::ids::deliveryCheck, 1.0f);
    editor.refresh();
    CHECK_FALSE (target->isVisible());
}

//==============================================================================
// Gained and Distortion readouts (DistortionMeter): meter-only.

namespace
{
    /** Plays a sine at `frequency` through in blocks. */
    void playTone (keel::KeelProcessor& p, double seconds, float amplitude, double frequency)
    {
        juce::AudioBuffer<float> buffer (2, 512);
        juce::MidiBuffer midi;
        double phase = 0.0;
        for (int b = 0; b < static_cast<int> (seconds * rate / 512); ++b)
        {
            for (int i = 0; i < 512; ++i)
            {
                const float v = amplitude * static_cast<float> (std::sin (phase));
                phase += 2.0 * std::numbers::pi * frequency / rate;
                buffer.setSample (0, i, v);
                buffer.setSample (1, i, v);
            }
            p.processBlock (buffer, midi);
        }
    }
}

TEST_CASE ("Distortion readout: nothing before audio, the floor when nothing is limited, a reading when it is", "[plugin][distortion]")
{
    keel::KeelProcessor processor;
    prepare (processor);
    CHECK (std::isnan (processor.meters.distortion.load()));
    CHECK (std::isnan (processor.meters.distortionOverall.load()));

    playTone (processor, 2.0, 0.1f, 440.0); // -20 dBFS: no gain reduction (4x oversampling, true peak 8x)
    CHECK (processor.meters.distortion.load() < -120.0f);
    CHECK (processor.meters.distortionOverall.load() < -120.0f);

    set (processor, keel::ids::input, 24.0f); // 4 dB past full scale into a -1 dB ceiling, with Forward's clipper
    set (processor, keel::ids::clipBalance, 50.0f);
    playTone (processor, 2.0, 0.1f, 440.0);
    const float recent = processor.meters.distortion.load();
    CHECK (recent > -80.0f);
    CHECK (recent < 0.0f);
    CHECK (processor.meters.distortionOverall.load() > -100.0f); // since reset, mostly limited
    CHECK (processor.meters.shortTerm.load() - processor.meters.inputShortTerm.load() > 10.0f); // Gained: -20 dBFS in, about -2 out

    processor.resetMeters();
    playTone (processor, 2.0, 0.1f, 440.0);
    CHECK_THAT (processor.meters.distortionOverall.load(), WithinAbs (recent, 1.0)); // steady: overall agrees with recent
}

TEST_CASE ("Distortion readout leaves out what the DC filter does on purpose", "[plugin][distortion]")
{
    // At 30 Hz the filter turns the phase by about 14 degrees: about -12 dB of
    // residual if the readout compared the filtered output with the raw input.
    keel::KeelProcessor processor;
    set (processor, keel::ids::dcFilter, 1.0f);
    prepare (processor);
    playTone (processor, 4.0, 0.1f, 30.0);
    CHECK (processor.meters.distortion.load() < -100.0f);

    // Switched off: the reading pauses, then the plain input applies again.
    set (processor, keel::ids::dcFilter, 0.0f);
    playTone (processor, 3.0, 0.1f, 30.0);
    CHECK (processor.meters.distortion.load() < -100.0f);
}

TEST_CASE ("Lookahead is 5 ms by default and in sessions saved before it existed", "[plugin][state][lookahead]")
{
    keel::KeelProcessor source;
    CHECK (value (source, keel::ids::lookahead) == 5.0f);

    // A session from before the parameter: its state has no entry for it.
    juce::MemoryBlock state;
    source.getStateInformation (state);
    auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), static_cast<int> (state.getSize()));
    REQUIRE (xml != nullptr);
    int removed = 0;
    for (auto* child = xml->getFirstChildElement(); child != nullptr;)
    {
        auto* next = child->getNextElement();
        if (child->getStringAttribute ("id") == keel::ids::lookahead)
        {
            xml->removeChildElement (child, true);
            ++removed;
        }
        child = next;
    }
    REQUIRE (removed == 1);
    juce::MemoryBlock old;
    juce::AudioProcessor::copyXmlToBinary (*xml, old);

    keel::KeelProcessor restored;
    set (restored, keel::ids::lookahead, 0.5f);
    restored.setStateInformation (old.getData(), static_cast<int> (old.getSize()));
    CHECK (value (restored, keel::ids::lookahead) == 5.0f);
}

TEST_CASE ("Lookahead: the default plays exactly as before; shorter cuts the latency by the difference", "[plugin][lookahead]")
{
    keel::KeelProcessor before, shorter;
    set (before, keel::ids::input, 9.0f);
    set (shorter, keel::ids::input, 9.0f);
    prepare (before);
    prepare (shorter);
    const int fullLatency = before.getLatencySamples();
    // As shipped: 4x oversampling, true peak 8x, 5 ms look-ahead (240 samples at 48 kHz).
    CHECK (before.currentLatency() == fullLatency);

    set (shorter, keel::ids::lookahead, 1.5f);
    juce::AudioBuffer<float> a (2, 512), b (2, 512);
    juce::MidiBuffer midi;
    juce::Random random (11);
    float peak = 0.0f;
    for (int block = 0; block < 200; ++block)
    {
        for (int i = 0; i < 512; ++i)
            for (int ch = 0; ch < 2; ++ch)
            {
                const float x = 0.9f * (random.nextFloat() * 2.0f - 1.0f);
                a.setSample (ch, i, x);
                b.setSample (ch, i, x);
            }
        before.processBlock (a, midi);
        shorter.processBlock (b, midi);
        peak = juce::jmax (peak, b.getMagnitude (0, 512));
    }
    CHECK (shorter.currentLatency() == fullLatency - (240 - 72)); // 1.5 ms is 72 samples at 48 kHz
    CHECK (peak <= static_cast<float> (juce::Decibels::decibelsToGain (-1.0)));

    // A default processor and one whose Lookahead was moved and put back play identically.
    keel::KeelProcessor plain, roundTrip;
    set (roundTrip, keel::ids::lookahead, 0.3f);
    set (roundTrip, keel::ids::lookahead, 5.0f);
    for (auto* p : { &plain, &roundTrip })
    {
        set (*p, keel::ids::input, 9.0f);
        prepare (*p);
    }
    for (int block = 0; block < 100; ++block)
    {
        for (int i = 0; i < 512; ++i)
            for (int ch = 0; ch < 2; ++ch)
            {
                const float x = 0.9f * (random.nextFloat() * 2.0f - 1.0f);
                a.setSample (ch, i, x);
                b.setSample (ch, i, x);
            }
        plain.processBlock (a, midi);
        roundTrip.processBlock (b, midi);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 512; ++i)
                REQUIRE (a.getSample (ch, i) == b.getSample (ch, i));
    }
}

TEST_CASE ("Choosing a style leaves Lookahead where it is", "[plugin][styles][lookahead]")
{
    keel::KeelProcessor processor;
    set (processor, keel::ids::lookahead, 2.0f);
    for (const auto& style : keel::styles())
    {
        keel::applyStyle (style, processor.parameters);
        CHECK_THAT (value (processor, keel::ids::lookahead), WithinAbs (2.0, 0.01));
    }
}

TEST_CASE ("Key Input is off by default and in sessions saved before it existed", "[plugin][state][key]")
{
    keel::KeelProcessor source;
    CHECK (value (source, keel::ids::keyInput) == 0.0f);
    CHECK_THAT (value (source, keel::ids::keyGain), WithinAbs (0.0, 1.0e-4));

    // A session from before the parameters: its state has no entry for them.
    juce::MemoryBlock state;
    source.getStateInformation (state);
    auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), static_cast<int> (state.getSize()));
    REQUIRE (xml != nullptr);
    int removed = 0;
    for (auto* child = xml->getFirstChildElement(); child != nullptr;)
    {
        auto* next = child->getNextElement();
        const auto id = child->getStringAttribute ("id");
        if (id == keel::ids::keyInput || id == keel::ids::keyGain)
        {
            xml->removeChildElement (child, true);
            ++removed;
        }
        child = next;
    }
    REQUIRE (removed == 2);
    juce::MemoryBlock old;
    juce::AudioProcessor::copyXmlToBinary (*xml, old);

    keel::KeelProcessor restored;
    set (restored, keel::ids::keyInput, 1.0f);
    set (restored, keel::ids::keyGain, 6.0f);
    restored.setStateInformation (old.getData(), static_cast<int> (old.getSize()));
    CHECK (value (restored, keel::ids::keyInput) == 0.0f);
    CHECK_THAT (value (restored, keel::ids::keyGain), WithinAbs (0.0, 1.0e-4));
}

TEST_CASE ("Side-chain bus: off, mono or stereo; the main bus stays matched", "[plugin][key]")
{
    keel::KeelProcessor p;
    REQUIRE (p.getBusCount (true) == 2);
    CHECK_FALSE (p.getBus (true, 1)->isEnabled()); // off until the host routes a key

    for (const auto& set : { juce::AudioChannelSet::disabled(), juce::AudioChannelSet::mono(), juce::AudioChannelSet::stereo() })
    {
        auto layout = p.getBusesLayout();
        layout.inputBuses.getReference (1) = set;
        CHECK (p.checkBusesLayoutSupported (layout));
    }
    auto layout = p.getBusesLayout();
    layout.inputBuses.getReference (1) = juce::AudioChannelSet::create5point1();
    CHECK_FALSE (p.checkBusesLayoutSupported (layout));
}

namespace
{
    /** Plays noise through p with a key on channels 2-3 (if the side-chain is on). */
    std::vector<float> playWithKey (keel::KeelProcessor& p, float audioLevel, float keyLevel, int blocks)
    {
        const int channels = p.getTotalNumInputChannels();
        juce::AudioBuffer<float> buffer (juce::jmax (2, channels), 512);
        juce::MidiBuffer midi;
        juce::Random random (31);
        std::vector<float> left;
        double phase = 0.0;
        for (int b = 0; b < blocks; ++b)
        {
            for (int i = 0; i < 512; ++i)
            {
                const float x = audioLevel * (random.nextFloat() * 2.0f - 1.0f);
                buffer.setSample (0, i, x);
                buffer.setSample (1, i, x);
                const float k = keyLevel * static_cast<float> (std::sin (phase));
                phase += 2.0 * std::numbers::pi * 200.0 / rate;
                for (int ch = 2; ch < buffer.getNumChannels(); ++ch)
                    buffer.setSample (ch, i, k);
            }
            p.processBlock (buffer, midi);
            left.insert (left.end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + 512);
        }
        return left;
    }

    void prepareWithKey (keel::KeelProcessor& p)
    {
        auto layout = p.getBusesLayout();
        layout.inputBuses.getReference (1) = juce::AudioChannelSet::stereo();
        REQUIRE (p.setBusesLayout (layout));
        p.prepareToPlay (rate, 512);
    }
}

TEST_CASE ("Key Input: off, or on with no key routed, plays exactly as before; on, a loud key turns the master down", "[plugin][key]")
{
    keel::KeelProcessor plain, routedOff, onUnrouted, keyed;
    for (auto* p : { &plain, &routedOff, &onUnrouted, &keyed })
        set (*p, keel::ids::input, 6.0f);
    set (onUnrouted, keel::ids::keyInput, 1.0f);
    set (keyed, keel::ids::keyInput, 1.0f);

    prepare (plain);
    prepare (onUnrouted);
    prepareWithKey (routedOff);
    prepareWithKey (keyed);
    CHECK (keyed.getLatencySamples() == plain.getLatencySamples());

    // Audio at -20 dBFS (+6 dB input: -14), never limited on its own; the key peaks at +5 dBFS.
    const float audio = 0.1f, key = 1.78f;
    const auto a = playWithKey (plain, audio, key, 150);
    const auto b = playWithKey (routedOff, audio, key, 150);
    const auto c = playWithKey (onUnrouted, audio, key, 150);
    const auto d = playWithKey (keyed, audio, key, 150);
    CHECK (a == b);
    CHECK (a == c);
    CHECK (keyed.keyConnected.load());
    CHECK_FALSE (plain.keyConnected.load());

    // Keyed: the master comes down by what the key needs against the -1 dB ceiling
    // (about 6 dB), and never goes over the ceiling.
    float peakPlain = 0.0f, peakKeyed = 0.0f, worst = 0.0f;
    for (std::size_t n = a.size() / 2; n < a.size(); ++n)
    {
        peakPlain = juce::jmax (peakPlain, std::abs (a[n]));
        peakKeyed = juce::jmax (peakKeyed, std::abs (d[n]));
    }
    for (float v : d)
        worst = juce::jmax (worst, std::abs (v));
    const double drop = juce::Decibels::gainToDecibels (peakKeyed / peakPlain);
    CAPTURE (drop);
    CHECK (drop < -5.0);
    CHECK (drop > -7.5);
    CHECK (worst <= static_cast<float> (juce::Decibels::decibelsToGain (-1.0)));

    // Key Gain counts the key less: -12 dB puts it under the ceiling, and nothing happens.
    keel::KeelProcessor quieter;
    set (quieter, keel::ids::input, 6.0f);
    set (quieter, keel::ids::keyInput, 1.0f);
    set (quieter, keel::ids::keyGain, -12.0f);
    prepareWithKey (quieter);
    CHECK (playWithKey (quieter, audio, key, 150) == a);
}

TEST_CASE ("Aim is off by default and in sessions saved before it existed", "[plugin][state][aim]")
{
    keel::KeelProcessor source;
    CHECK (value (source, keel::ids::aim) == 0.0f);
    CHECK_THAT (value (source, keel::ids::aimTarget), WithinAbs (-14.0, 1.0e-4));

    juce::MemoryBlock state;
    source.getStateInformation (state);
    auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), static_cast<int> (state.getSize()));
    REQUIRE (xml != nullptr);
    int removed = 0;
    for (auto* child = xml->getFirstChildElement(); child != nullptr;)
    {
        auto* next = child->getNextElement();
        const auto id = child->getStringAttribute ("id");
        if (id == keel::ids::aim || id == keel::ids::aimTarget)
        {
            xml->removeChildElement (child, true);
            ++removed;
        }
        child = next;
    }
    REQUIRE (removed == 2);
    juce::MemoryBlock old;
    juce::AudioProcessor::copyXmlToBinary (*xml, old);

    keel::KeelProcessor restored;
    set (restored, keel::ids::aim, 1.0f);
    set (restored, keel::ids::aimTarget, -9.0f);
    restored.setStateInformation (old.getData(), static_cast<int> (old.getSize()));
    CHECK (value (restored, keel::ids::aim) == 0.0f);
    CHECK_THAT (value (restored, keel::ids::aimTarget), WithinAbs (-14.0, 1.0e-4));
}

TEST_CASE ("Aim: off leaves Input alone; on, it moves Input until the master reaches the target", "[plugin][aim]")
{
    // A 440 Hz sine at 0.1 in both channels: about -20 LUFS, far below the ceiling,
    // so the chain is linear and the Input needed is the target minus the input's loudness.
    keel::KeelProcessor off, on;
    prepare (off);
    prepare (on);
    set (on, keel::ids::aim, 1.0f);
    set (on, keel::ids::aimTarget, -14.0f);

    for (int second = 0; second < 30; ++second)
    {
        play (off, 1.0, 0.1f);
        play (on, 1.0, 0.1f);
        off.applyAim(); // what the timer does
        on.applyAim();
    }

    CHECK (value (off, keel::ids::input) == 0.0f);
    CHECK (off.aimState.load() == keel::KeelProcessor::AimState::off);

    // The sine's loudness, measured the same way: 0.1 peak, two channels, K-weighting near 0 dB at 440 Hz.
    const double inputLufs = -0.691 + 10.0 * std::log10 (2.0 * 0.5 * 0.01);
    CHECK_THAT (value (on, keel::ids::input), WithinAbs (-14.0 - inputLufs, 0.2));
    CHECK (on.aimState.load() == keel::KeelProcessor::AimState::settled);
    CHECK_THAT (on.meters.shortTerm.load(), WithinAbs (-14.0, 0.15));
}

TEST_CASE ("Every parameter's text conversion round-trips consistently", "[plugin][state]")
{
    keel::KeelProcessor processor;
    for (auto* param : processor.getParameters())
    {
        INFO ("parameter: " << param->getName (64).toStdString());
        for (int i = 0; i <= 200; ++i)
        {
            const float v0 = static_cast<float> (i) / 200.0f;
            const auto text1 = param->getText (v0, 256);
            const float v1 = param->getValueForText (text1);
            const auto text2 = param->getText (v1, 256);
            CHECK (text2 == text1);
        }
        const float edge = 0.6462814335427688f;
        const auto text1 = param->getText (edge, 256);
        const float v1 = param->getValueForText (text1);
        CHECK (param->getText (v1, 256) == text1);
    }
}

TEST_CASE ("Visible controls in the editor do not overlap and build label is shown", "[plugin][editor]")
{
    CHECK (keel::KeelEditor::buildLabel().startsWith ("v"));

    keel::KeelProcessor processor;
    keel::KeelEditor editor (processor);

    auto checkNoOverlaps = [&]
    {
        std::vector<std::pair<juce::String, juce::Rectangle<int>>> boxes;
        for (auto* param : processor.getParameters())
            if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*> (param))
                if (auto* c = editor.controlFor (withId->getParameterID()); c != nullptr && c->isVisible())
                    boxes.emplace_back (withId->getParameterID(), c->getBounds());

        for (std::size_t i = 0; i < boxes.size(); ++i)
            for (std::size_t j = i + 1; j < boxes.size(); ++j)
            {
                INFO (boxes[i].first.toStdString() << " vs " << boxes[j].first.toStdString());
                CHECK_FALSE (boxes[i].second.intersects (boxes[j].second));
            }
    };

    editor.refresh();
    checkNoOverlaps();

    // Open Advanced, Custom Streaming Preview and Custom Delivery Check too.
    set (processor, keel::ids::preview, 3.0f);
    set (processor, keel::ids::deliveryCheck, static_cast<float> (keel::delivery::specs.size() + 1));
    editor.setAdvancedVisible (true);
    editor.refresh();
    checkNoOverlaps();
}

TEST_CASE ("Sliders reset to parameter defaults on double-click and inactive controls dim", "[plugin][editor]")
{
    keel::KeelProcessor processor;
    keel::KeelEditor editor (processor);
    editor.setAdvancedVisible (true);
    editor.refresh();

    int sliderCount = 0;
    for (auto* param : processor.getParameters())
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (param))
            if (auto* slider = dynamic_cast<juce::Slider*> (editor.controlFor (ranged->getParameterID())))
            {
                ++sliderCount;
                INFO ("slider: " << ranged->getParameterID().toStdString());
                CHECK (slider->isDoubleClickReturnEnabled());
                const double expected = static_cast<double> (ranged->convertFrom0to1 (ranged->getDefaultValue()));
                CHECK_THAT (slider->getDoubleClickReturnValue(), WithinAbs (expected, 1.0e-4));
            }
    CHECK (sliderCount == 27); // 5 main/macro + 17 advanced + aimTarget + previewTarget + 3 custom delivery

    auto alphaOf = [&] (const char* id) { return editor.controlFor (id)->getAlpha(); };

    // Defaults: True Peak on, Dither off, Aim off, Key Input off, Stereo Link 100%.
    CHECK (alphaOf (keel::ids::truePeakGrid) == 1.0f);
    CHECK (alphaOf (keel::ids::tightTruePeak) == 1.0f);
    CHECK (alphaOf (keel::ids::ditherShaping) < 0.8f);
    CHECK (alphaOf (keel::ids::ditherShape) < 0.8f);
    CHECK (alphaOf (keel::ids::aimTarget) < 0.8f);
    CHECK (alphaOf (keel::ids::keyGain) < 0.8f);
    CHECK (alphaOf (keel::ids::keyLowEnd) < 0.8f);
    CHECK (alphaOf (keel::ids::steadyLink) < 0.8f);
    CHECK (alphaOf (keel::ids::lowBandLink) < 0.8f);

    // Dimmed controls remain enabled so hover explanations and pre-configuration keep working.
    CHECK (editor.controlFor (keel::ids::aimTarget)->isEnabled());
    CHECK (editor.controlFor (keel::ids::keyGain)->isEnabled());

    // Flip parent controls and confirm opacity tracks active state.
    set (processor, keel::ids::truePeak, 0.0f);
    set (processor, keel::ids::dither, 1.0f);
    set (processor, keel::ids::aim, 1.0f);
    set (processor, keel::ids::keyInput, 1.0f);
    set (processor, keel::ids::stereoLink, 50.0f);
    editor.refresh();

    CHECK (alphaOf (keel::ids::truePeakGrid) < 0.8f);
    CHECK (alphaOf (keel::ids::tightTruePeak) < 0.8f);
    CHECK (alphaOf (keel::ids::ditherShaping) == 1.0f);
    CHECK (alphaOf (keel::ids::ditherShape) < 0.8f); // Shaped is still off
    CHECK (alphaOf (keel::ids::aimTarget) == 1.0f);
    CHECK (alphaOf (keel::ids::keyGain) == 1.0f);
    CHECK (alphaOf (keel::ids::keyLowEnd) == 1.0f);
    CHECK (alphaOf (keel::ids::steadyLink) == 1.0f);
    CHECK (alphaOf (keel::ids::lowBandLink) == 1.0f);

    set (processor, keel::ids::ditherShaping, 1.0f);
    editor.refresh();
    CHECK (alphaOf (keel::ids::ditherShape) == 1.0f);
}

TEST_CASE ("Concurrent audio processing and parameter/UI traffic stays race-free", "[plugin][thread]")
{
    keel::KeelProcessor processor;
    auto layouts = processor.getBusesLayout();
    layouts.inputBuses.getReference (1) = juce::AudioChannelSet::stereo();
    REQUIRE (processor.setBusesLayout (layouts));
    processor.prepareToPlay (rate, 256);

    std::atomic<bool> stop { false };
    std::atomic<bool> audioOk { true };

    std::thread audio ([&]
    {
        juce::AudioBuffer<float> buffer (4, 256);
        juce::MidiBuffer midi;
        juce::Random rng (77);
        for (int block = 0; block < 300; ++block)
        {
            for (int ch = 0; ch < 4; ++ch)
                for (int i = 0; i < 256; ++i)
                    buffer.setSample (ch, i, 0.8f * (rng.nextFloat() * 2.0f - 1.0f));

            processor.processBlock (buffer, midi);

            for (int ch = 0; ch < 2; ++ch)
            {
                const float* out = buffer.getReadPointer (ch);
                for (int i = 0; i < 256; ++i)
                    if (! std::isfinite (out[i]))
                        audioOk.store (false, std::memory_order_relaxed);
            }
        }
        stop.store (true, std::memory_order_release);
    });

    // Concurrently exercise every cross-thread path a host or editor can call while audio runs.
    const auto& allStyles = keel::styles();
    int step = 0;
    while (! stop.load (std::memory_order_acquire))
    {
        const int s = step++;
        set (processor, keel::ids::input, static_cast<float> ((s * 3) % 18));
        set (processor, keel::ids::ceiling, -1.0f - static_cast<float> (s % 4) * 0.5f);
        set (processor, keel::ids::oversampling, static_cast<float> (s % 4)); // Off..8x
        set (processor, keel::ids::truePeak, (s % 2) ? 1.0f : 0.0f);
        set (processor, keel::ids::tightTruePeak, (s % 3 == 0) ? 1.0f : 0.0f);
        set (processor, keel::ids::finePeaks, (s % 2) ? 0.0f : 1.0f);
        set (processor, keel::ids::dcFilter, (s % 5 == 0) ? 1.0f : 0.0f);
        set (processor, keel::ids::lookahead, 0.5f + static_cast<float> (s % 5));
        set (processor, keel::ids::exactClip, (s % 2) ? 1.0f : 0.0f);
        set (processor, keel::ids::keyInput, (s % 2) ? 1.0f : 0.0f);
        set (processor, keel::ids::keyLowEnd, (s % 3 == 0) ? 1.0f : 0.0f);
        set (processor, keel::ids::steadyLink, static_cast<float> ((s % 5) * 25));
        set (processor, keel::ids::listen, static_cast<float> (s % 3));
        set (processor, keel::ids::preview, static_cast<float> (s % 4));
        set (processor, keel::ids::dither, static_cast<float> (s % 4));
        set (processor, keel::ids::ditherShaping, (s % 2) ? 1.0f : 0.0f);
        set (processor, keel::ids::ditherShape, static_cast<float> (s % 2));
        set (processor, keel::ids::aim, (s % 4 == 0) ? 1.0f : 0.0f);
        if (s % 7 == 0)
            keel::applyStyle (allStyles[static_cast<std::size_t> (s) % allStyles.size()], processor.parameters);
        if (s % 11 == 0)
            processor.resetMeters();

        processor.applyAim();
        (void) processor.baseSettings();
        (void) processor.effectiveSettings();
        (void) processor.currentLatency();
        (void) processor.meters.momentary.load();
        (void) processor.meters.shortTerm.load();
        (void) processor.meters.integrated.load();
        (void) processor.meters.truePeak.load();
        (void) processor.meters.distortion.load();
        (void) processor.meters.takeGainReductionPeak();
        (void) processor.aimState.load();
        (void) processor.keyConnected.load();

        if (s % 13 == 0)
        {
            juce::MemoryBlock state;
            processor.getStateInformation (state);
            CHECK (state.getSize() > 0);
        }
    }

    audio.join();
    CHECK (audioOk.load());
}

namespace
{
    struct GoldenSummary
    {
        int latency = 0;
        double rmsL = 0.0;
        double rmsR = 0.0;
        double rmsDiff = 0.0;
        double peak = 0.0;
    };

    /** Deterministic 1-second stereo master signal exercising bass hold, slow ride,
        transients, clipper, stereo linking and true-peak safety. */
    GoldenSummary renderGolden (keel::KeelProcessor& p)
    {
        constexpr int totalSamples = 48000;
        constexpr int blockSize = 512;
        p.prepareToPlay (rate, blockSize);
        juce::AudioBuffer<float> buffer (2, blockSize);
        juce::MidiBuffer midi;

        double sumL2 = 0.0, sumR2 = 0.0, sumDiff2 = 0.0;
        double maxAbs = 0.0;

        for (int pos = 0; pos < totalSamples; pos += blockSize)
        {
            const int n = juce::jmin (blockSize, totalSamples - pos);
            buffer.setSize (2, n, false, false, true);
            for (int i = 0; i < n; ++i)
            {
                const double t = static_cast<double> (pos + i) / rate;
                const double beat = std::fmod (t, 0.25);
                const double sub = 0.45 * std::exp (-beat * 9.0) * std::sin (2.0 * std::numbers::pi * 60.0 * t);
                const double chord = 0.22 * std::sin (2.0 * std::numbers::pi * 330.0 * t)
                                     + 0.18 * std::sin (2.0 * std::numbers::pi * 523.25 * t);
                const double hitL = 0.60 * std::exp (-beat * 45.0) * std::sin (2.0 * std::numbers::pi * 2400.0 * t);
                const double hitR = 0.55 * std::exp (-std::fmod (t + 0.125, 0.25) * 40.0) * std::sin (2.0 * std::numbers::pi * 7100.0 * t);
                buffer.setSample (0, i, static_cast<float> (sub + 1.10 * chord + hitL));
                buffer.setSample (1, i, static_cast<float> (sub + 0.85 * chord + hitR));
            }
            p.processBlock (buffer, midi);

            const float* l = buffer.getReadPointer (0);
            const float* r = buffer.getReadPointer (1);
            for (int i = 0; i < n; ++i)
            {
                const double lv = l[i], rv = r[i];
                sumL2 += lv * lv;
                sumR2 += rv * rv;
                const double d = lv - rv;
                sumDiff2 += d * d;
                maxAbs = std::max (maxAbs, std::max (std::abs (lv), std::abs (rv)));
            }
        }

        return { p.currentLatency(),
                 std::sqrt (sumL2 / totalSamples),
                 std::sqrt (sumR2 / totalSamples),
                 std::sqrt (sumDiff2 / totalSamples),
                 maxAbs };
    }
}

TEST_CASE ("v0.1 styles keep their golden renders and latency", "[plugin][styles][golden]")
{
    struct ExpectedStyle
    {
        const char* name;
        int latency;
        double rmsL;
        double rmsR;
        double rmsDiff;
        double peak;
    };

    // Frozen v0.1 golden figures for the deterministic 1-second stereo signal at
    // 48 kHz, Input +8 dB, Ceiling -1 dB, default 4x oversampling and 8x true peak.
    // Once v0.1 ships, existing styles are never retuned; new sounds arrive as new styles.
    constexpr ExpectedStyle expected[] = {
        { "Clear",       465, 0.3305055, 0.2827190, 0.1302488, 0.8696998 },
        { "Dense",       465, 0.3476868, 0.2967847, 0.1345667, 0.8696998 },
        { "Punch",       465, 0.2860482, 0.2467649, 0.1261464, 0.8696998 },
        { "Steady Bass", 465, 0.2830492, 0.2442176, 0.1199515, 0.8696998 },
        { "Forward",     465, 0.3816822, 0.3303830, 0.1617074, 0.8696998 },
        { "Wide",        465, 0.3386162, 0.2895220, 0.1394981, 0.8696997 },
        { "Rounded",     465, 0.4460876, 0.3992797, 0.1919278, 0.8696998 },
    };

    const auto& allStyles = keel::styles();
    REQUIRE (allStyles.size() >= std::size (expected));
    const double ceilingGain = juce::Decibels::decibelsToGain (-1.0);

    for (std::size_t i = 0; i < std::size (expected); ++i)
    {
        INFO ("style: " << expected[i].name);
        REQUIRE (allStyles[i].name == expected[i].name);

        keel::KeelProcessor p;
        keel::applyStyle (allStyles[i], p.parameters);
        set (p, keel::ids::input, 8.0f);
        set (p, keel::ids::ceiling, -1.0f);

        const auto got = renderGolden (p);
        CHECK (got.latency == expected[i].latency);
        CHECK (got.peak <= ceilingGain);
        CHECK_THAT (got.rmsL, WithinAbs (expected[i].rmsL, 1.0e-4));
        CHECK_THAT (got.rmsR, WithinAbs (expected[i].rmsR, 1.0e-4));
        CHECK_THAT (got.rmsDiff, WithinAbs (expected[i].rmsDiff, 1.0e-4));
        CHECK_THAT (got.peak, WithinAbs (expected[i].peak, 1.0e-4));
    }
}

TEST_CASE ("A frozen v0.1 session loads with every parameter and matches its golden render", "[plugin][state][golden]")
{
    // Exact stateVersion=1 XML saved by Keel v0.1, plus an unknown future parameter
    // to ensure older/newer sessions remain resilient across versions.
    static constexpr const char* frozenV01Xml = R"xml(<?xml version="1.0" encoding="UTF-8"?>
<Keel stateVersion="1">
  <PARAM id="aim" value="0.0"/>
  <PARAM id="aimTarget" value="-14.0"/>
  <PARAM id="attack" value="2.200000047683716"/>
  <PARAM id="ceiling" value="-1.5"/>
  <PARAM id="clipBalance" value="35.0"/>
  <PARAM id="clipKnee" value="45.0"/>
  <PARAM id="dcFilter" value="1.0"/>
  <PARAM id="deliveryCheck" value="1.0"/>
  <PARAM id="deliveryPeak" value="-1.0"/>
  <PARAM id="deliveryTarget" value="-14.0"/>
  <PARAM id="deliveryTolerance" value="1.0"/>
  <PARAM id="dither" value="0.0"/>
  <PARAM id="ditherShape" value="0.0"/>
  <PARAM id="ditherShaping" value="0.0"/>
  <PARAM id="edge" value="20.0"/>
  <PARAM id="exactClip" value="1.0"/>
  <PARAM id="finePeaks" value="1.0"/>
  <PARAM id="highWeight" value="-1.0"/>
  <PARAM id="hold" value="3.0"/>
  <PARAM id="input" value="6.5"/>
  <PARAM id="keyGain" value="0.0"/>
  <PARAM id="keyInput" value="0.0"/>
  <PARAM id="keyLowEnd" value="0.0"/>
  <PARAM id="listen" value="0.0"/>
  <PARAM id="lookahead" value="2.499999761581421"/>
  <PARAM id="lowBandLink" value="70.0"/>
  <PARAM id="lowEndHold" value="80.0"/>
  <PARAM id="lowEndStability" value="-10.0"/>
  <PARAM id="lowWeight" value="-3.0"/>
  <PARAM id="midWeight" value="1.5"/>
  <PARAM id="msLink" value="75.0"/>
  <PARAM id="oversampling" value="2.0"/>
  <PARAM id="preview" value="0.0"/>
  <PARAM id="previewTarget" value="-14.0"/>
  <PARAM id="punchDensity" value="15.0"/>
  <PARAM id="release" value="75.00003051757812"/>
  <PARAM id="releaseAdapt" value="65.0"/>
  <PARAM id="ride" value="25.0"/>
  <PARAM id="steadyLink" value="50.0"/>
  <PARAM id="stereoLink" value="60.0"/>
  <PARAM id="tightTruePeak" value="1.0"/>
  <PARAM id="truePeak" value="1.0"/>
  <PARAM id="truePeakGrid" value="1.0"/>
  <PARAM id="futureOption" value="42.0"/>
</Keel>
)xml";

    auto parsed = juce::parseXML (frozenV01Xml);
    REQUIRE (parsed != nullptr);
    juce::MemoryBlock state;
    juce::AudioProcessor::copyXmlToBinary (*parsed, state);

    keel::KeelProcessor restored;
    // Scramble parameters before loading so every restored value is proven to come from the blob.
    set (restored, keel::ids::input, 19.0f);
    set (restored, keel::ids::ceiling, -6.0f);
    set (restored, keel::ids::lookahead, 0.5f);
    set (restored, keel::ids::oversampling, 0.0f);
    set (restored, keel::ids::truePeak, 0.0f);
    set (restored, keel::ids::steadyLink, 0.0f);

    restored.setStateInformation (state.getData(), static_cast<int> (state.getSize()));

    CHECK_THAT (value (restored, keel::ids::input), WithinAbs (6.5, 1.0e-4));
    CHECK_THAT (value (restored, keel::ids::ceiling), WithinAbs (-1.5, 1.0e-4));
    CHECK_THAT (value (restored, keel::ids::attack), WithinAbs (2.2, 1.0e-3));
    CHECK_THAT (value (restored, keel::ids::hold), WithinAbs (3.0, 1.0e-3));
    CHECK_THAT (value (restored, keel::ids::release), WithinAbs (75.0, 1.0e-2));
    CHECK_THAT (value (restored, keel::ids::lookahead), WithinAbs (2.5, 1.0e-3));
    CHECK (value (restored, keel::ids::tightTruePeak) == 1.0f);
    CHECK (value (restored, keel::ids::finePeaks) == 1.0f);
    CHECK (value (restored, keel::ids::dcFilter) == 1.0f);
    CHECK (value (restored, keel::ids::exactClip) == 1.0f);
    CHECK_THAT (value (restored, keel::ids::steadyLink), WithinAbs (50.0, 1.0e-4));
    CHECK_THAT (value (restored, keel::ids::stereoLink), WithinAbs (60.0, 1.0e-4));

    const auto got = renderGolden (restored);
    CHECK (got.latency == 345);
    CHECK (got.peak <= juce::Decibels::decibelsToGain (-1.5));
    CHECK_THAT (got.rmsL, WithinAbs (0.3231915, 1.0e-4));
    CHECK_THAT (got.rmsR, WithinAbs (0.2762886, 1.0e-4));
    CHECK_THAT (got.rmsDiff, WithinAbs (0.1372376, 1.0e-4));
    CHECK_THAT (got.peak, WithinAbs (0.8399542, 1.0e-4));
}

TEST_CASE ("Corrupt, empty or foreign state never crashes or overwrites parameters", "[plugin][state]")
{
    keel::KeelProcessor processor;
    set (processor, keel::ids::input, 7.25f);
    set (processor, keel::ids::ceiling, -2.5f);

    processor.setStateInformation (nullptr, 0);
    const char garbage[] = "not a valid JUCE XML binary state blob";
    processor.setStateInformation (garbage, static_cast<int> (sizeof (garbage)));

    auto foreignXml = juce::parseXML ("<OtherPlugin><PARAM id=\"input\" value=\"0.0\"/></OtherPlugin>");
    REQUIRE (foreignXml != nullptr);
    juce::MemoryBlock foreign;
    juce::AudioProcessor::copyXmlToBinary (*foreignXml, foreign);
    processor.setStateInformation (foreign.getData(), static_cast<int> (foreign.getSize()));

    CHECK_THAT (value (processor, keel::ids::input), WithinAbs (7.25, 1.0e-4));
    CHECK_THAT (value (processor, keel::ids::ceiling), WithinAbs (-2.5, 1.0e-4));
}

namespace
{
    /** Repeatable noise well over the ceiling, so the limiter is always at work. */
    std::vector<float> loudNoise (int samples)
    {
        juce::Random random (20261223);
        std::vector<float> noise (static_cast<std::size_t> (samples));
        for (auto& v : noise)
            v = 3.0f * (random.nextFloat() - 0.5f);
        return noise;
    }

    /** Plays `input` through both channels (the right at half level), bypassed from `from` to `to`. */
    std::vector<float> playBypassing (keel::KeelProcessor& p, const std::vector<float>& input, int from, int to, int blockSize = 256)
    {
        std::vector<float> output;
        juce::AudioBuffer<float> buffer (2, blockSize);
        juce::MidiBuffer midi;
        for (int start = 0; start + blockSize <= static_cast<int> (input.size()); start += blockSize)
        {
            for (int i = 0; i < blockSize; ++i)
            {
                buffer.setSample (0, i, input[static_cast<std::size_t> (start + i)]);
                buffer.setSample (1, i, 0.5f * input[static_cast<std::size_t> (start + i)]);
            }
            if (start >= from && start < to)
                p.processBlockBypassed (buffer, midi);
            else
                p.processBlock (buffer, midi);
            output.insert (output.end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + blockSize);
        }
        return output;
    }
}

TEST_CASE ("Host bypass plays the untouched input at the reported latency, in every mode", "[plugin][bypass]")
{
    const auto input = loudNoise (256 * 200);

    for (int oversampling = 0; oversampling < 6; ++oversampling)
        for (float listening : { 0.0f, 1.0f, 2.0f })
        {
            INFO ("oversampling " << oversampling << ", listening " << listening);
            keel::KeelProcessor processor;
            set (processor, keel::ids::oversampling, static_cast<float> (oversampling));
            set (processor, keel::ids::listen, listening);
            set (processor, keel::ids::preview, 1.0f);
            set (processor, keel::ids::input, 6.0f);
            prepare (processor, 256);
            const int latency = processor.getLatencySamples();
            REQUIRE (latency > 0);

            // The fade lands exactly on its target after about 160 ms (30 blocks).
            const auto output = playBypassing (processor, input, 256 * 40, 256 * 200);
            int wrong = 0;
            for (std::size_t i = 256 * 80; i < output.size(); ++i)
                wrong += output[i] != input[i - static_cast<std::size_t> (latency)];
            CHECK (wrong == 0);
        }
}

TEST_CASE ("Coming back from bypass carries on as if it had never been switched", "[plugin][bypass]")
{
    const auto input = loudNoise (256 * 240);
    const auto run = [&input] (int from, int to)
    {
        keel::KeelProcessor processor;
        prepare (processor, 256);
        return playBypassing (processor, input, from, to);
    };
    const auto never = run (0, 0), bypassed = run (256 * 60, 256 * 120);

    int before = 0, after = 0;
    for (std::size_t i = 0; i < never.size(); ++i)
    {
        if (i < 256 * 60)
            before += never[i] != bypassed[i];
        else if (i >= 256 * 160)
            after += never[i] != bypassed[i];
    }
    CHECK (before == 0);
    CHECK (after == 0);
}

TEST_CASE ("Switching bypass fades rather than clicks", "[plugin][bypass]")
{
    // A steady tone 6 dB over: limited and untouched versions differ only in level, so any
    // step between neighbouring samples beyond the louder one's own slope is a click.
    std::vector<float> input (256 * 240);
    for (std::size_t i = 0; i < input.size(); ++i)
        input[i] = 1.8f * static_cast<float> (std::sin (2.0 * std::numbers::pi * 100.0 * static_cast<double> (i) / rate));

    keel::KeelProcessor processor;
    prepare (processor, 256);
    const auto output = playBypassing (processor, input, 256 * 100, 256 * 160);

    const double slope = 1.8 * 2.0 * std::numbers::pi * 100.0 / rate;
    double steepest = 0.0;
    for (std::size_t i = 256 * 20; i < output.size(); ++i)
        steepest = std::max (steepest, static_cast<double> (std::abs (output[i] - output[i - 1])));
    CHECK (steepest < 1.2 * slope);
}

TEST_CASE ("Aim holds still while the host bypasses Keel", "[plugin][bypass][aim]")
{
    keel::KeelProcessor processor;
    set (processor, keel::ids::aim, 1.0f);
    set (processor, keel::ids::aimTarget, -9.0f);
    prepare (processor, 256);

    std::vector<float> quiet = loudNoise (256 * 800);
    for (auto& v : quiet)
        v *= 0.05f;
    playBypassing (processor, quiet, 0, 256 * 800);
    processor.applyAim();
    CHECK (value (processor, keel::ids::input) == 0.0f);

    playBypassing (processor, quiet, 0, 0);
    processor.applyAim();
    CHECK (value (processor, keel::ids::input) > 0.0f);
}

TEST_CASE ("An offline bounce with Aim on plays at the Input Aim left, and is the same every time", "[plugin][aim]")
{
    std::vector<float> quiet = loudNoise (256 * 1200);
    for (auto& v : quiet)
        v *= 0.05f;

    // `movesEvery`: the interface timer runs by the clock, so how often it fires in a bounce is chance.
    const auto bounce = [&quiet] (int movesEvery)
    {
        keel::KeelProcessor processor;
        set (processor, keel::ids::aim, 1.0f);
        set (processor, keel::ids::aimTarget, -9.0f);
        set (processor, keel::ids::input, 6.0f);
        processor.setNonRealtime (true);
        prepare (processor, 256);

        std::vector<float> output;
        const int part = 256 * movesEvery;
        for (int start = 0; start + part <= static_cast<int> (quiet.size()); start += part)
        {
            const std::vector<float> piece (quiet.begin() + start, quiet.begin() + start + part);
            const auto played = playBypassing (processor, piece, 0, 0);
            output.insert (output.end(), played.begin(), played.end());
            processor.applyAim();
        }
        CHECK (std::abs (value (processor, keel::ids::input) - 6.0f) < 1.0e-5f);
        return output;
    };
    CHECK (bounce (40) == bounce (300));
}

TEST_CASE ("A host reset drops the audio still inside, so what plays next starts clean", "[plugin][reset]")
{
    const auto before = loudNoise (256 * 60);
    std::vector<float> next = loudNoise (256 * 100);
    std::reverse (next.begin(), next.end());

    for (int oversampling : { 0, 2, 4 })
        for (float listening : { 0.0f, 1.0f, 2.0f })
        {
            INFO ("oversampling choice " << oversampling << ", listening " << listening);
            const auto make = [&] (keel::KeelProcessor& p)
            {
                set (p, keel::ids::oversampling, static_cast<float> (oversampling));
                set (p, keel::ids::listen, listening);
                set (p, keel::ids::input, 12.0f);
                set (p, keel::ids::dcFilter, 1.0f);
                prepare (p, 256);
            };

            keel::KeelProcessor used;
            make (used);
            playBypassing (used, before, 0, 0);
            used.reset();
            const auto silence = playBypassing (used, std::vector<float> (256 * 40, 0.0f), 0, 0);
            CHECK (std::all_of (silence.begin(), silence.end(), [] (float v) { return juce::exactlyEqual (v, 0.0f); }));

            if (listening > 0.0f)
                continue; // Compare's level match remembers how loud the song is, on purpose

            // To the sample, what a new instance plays: a bounce doesn't depend on what was played before it.
            keel::KeelProcessor again, fresh;
            make (again);
            make (fresh);
            playBypassing (again, before, 0, 0);
            again.reset();
            CHECK (playBypassing (again, next, 0, 0) == playBypassing (fresh, next, 0, 0));
        }
}

TEST_CASE ("A host reset keeps the meters' readings: some hosts reset at every stop", "[plugin][reset]")
{
    keel::KeelProcessor p;
    prepare (p, 256);
    playBypassing (p, loudNoise (256 * 800), 0, 0);
    const float integrated = p.meters.integrated.load(), peak = p.meters.truePeak.load();
    REQUIRE (integrated > -60.0f);

    p.reset();
    playBypassing (p, std::vector<float> (256 * 8, 0.0f), 0, 0);
    CHECK (std::abs (p.meters.integrated.load() - integrated) < 0.2f);
    CHECK (juce::exactlyEqual (p.meters.truePeak.load(), peak));
}

namespace
{
    /** Plays in step with the preview's thread: no faster than ten times real time. */
    std::vector<float> playSlowly (keel::KeelProcessor& p, const std::vector<float>& input)
    {
        std::vector<float> output;
        for (std::size_t start = 0; start + 4096 <= input.size(); start += 4096)
        {
            const std::vector<float> piece (input.begin() + static_cast<std::ptrdiff_t> (start), input.begin() + static_cast<std::ptrdiff_t> (start) + 4096);
            const auto played = playBypassing (p, piece, 0, 0);
            output.insert (output.end(), played.begin(), played.end());
            juce::Thread::sleep (10);
        }
        return output;
    }
}

TEST_CASE ("The codec preview is heard and metered, and changes nothing else", "[plugin][codec][thread]")
{
    const auto input = loudNoise (4096 * 30);
    keel::KeelProcessor plain, previewed;
    for (auto* p : { &plain, &previewed })
        prepare (*p, 256);
    set (previewed, keel::ids::codecPreview, 2.0f);
    previewed.applyCodecPreview();

    const auto master = playSlowly (plain, input), heard = playSlowly (previewed, input);
    CHECK (std::isnan (plain.meters.codecTruePeak.load()));
    CHECK (std::isfinite (previewed.meters.codecTruePeak.load()));
    CHECK (std::equal (master.begin(), master.begin() + 8192, heard.begin())); // nothing old enough to play yet
    CHECK_FALSE (std::equal (master.end() - 8192, master.end(), heard.end() - 8192));

    // The meters read the real master, and the host is told the same latency.
    CHECK (juce::exactlyEqual (previewed.meters.integrated.load(), plain.meters.integrated.load()));
    CHECK (juce::exactlyEqual (previewed.meters.truePeak.load(), plain.meters.truePeak.load()));
    CHECK (previewed.currentLatency() == plain.currentLatency());

    // Delta doesn't play the codec's work.
    set (plain, keel::ids::listen, 2.0f);
    set (previewed, keel::ids::listen, 2.0f);
    playBypassing (plain, input, 0, 0);
    playBypassing (previewed, input, 0, 0);
    CHECK (playBypassing (plain, input, 0, 0) == playBypassing (previewed, input, 0, 0));
}

TEST_CASE ("A bounce with the codec preview left on is the master, bit for bit", "[plugin][codec]")
{
    const auto input = loudNoise (4096 * 10);
    const auto bounce = [&input] (float codec, bool playedFirst)
    {
        keel::KeelProcessor p;
        set (p, keel::ids::codecPreview, codec);
        prepare (p, 256);
        if (playedFirst)
        {
            playSlowly (p, input);
            p.reset();
        }
        p.setNonRealtime (true);
        return playBypassing (p, input, 0, 0);
    };
    const auto master = bounce (0.0f, false);
    CHECK (bounce (5.0f, false) == master);
    CHECK (bounce (5.0f, true) == master);
}
