#pragma once

#include "LookAndFeel.h"
#include "PresetStore.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <map>
#include <vector>

namespace keel
{
    class KeelProcessor;

    /** A scrolling trace of gain reduction: the deepest reduction in each interface
        frame, newest on the right. The scale grows from 6 dB as needed. */
    class GainReductionHistory final : public juce::Component
    {
    public:
        static constexpr int length = 300; // ten seconds at 30 frames a second

        void push (float reductionDb);
        void paint (juce::Graphics&) override;

        float scaleDb() const noexcept;
        float latest() const noexcept { return values[static_cast<std::size_t> ((next + length - 1) % length)]; }

    private:
        std::array<float, length> values {};
        int next = 0;
    };

    /** Keel's interface, laid out at one size (EditorWindow scales it). Along the top: what you hear (Output, Compare, Delta),
        the streaming preview, undo and redo, and the A and B settings. Below: input,
        ceiling and true peak, the macros, and the meters with the gain-reduction
        history and the exact latency. The
        Advanced panel opens beneath with every detailed control; where a macro
        has moved one, a gold arc shows where it now sits. The bar along the bottom
        explains whatever control the mouse is over. */
    class KeelEditor final : public juce::Component, private juce::Timer
    {
    public:
        explicit KeelEditor (KeelProcessor&);
        ~KeelEditor() override;

        void paint (juce::Graphics&) override;
        void resized() override;
        void mouseEnter (const juce::MouseEvent&) override;
        void mouseExit (const juce::MouseEvent&) override;
        bool keyPressed (const juce::KeyPress&) override;

        static constexpr int editorWidth = 940, compactHeight = 440, advancedHeight = 730;

        /** A labelled knob (public so tests can find and turn them). */
        struct Knob
        {
            juce::Slider slider { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::TextBoxBelow };
            juce::Label label;
            std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
        };

        Knob* knob (const juce::String& parameterId);

        /** The control bound to a parameter, if any. */
        juce::Component* controlFor (const juce::String& parameterId);

        void setAdvancedVisible (bool shouldShow);
        bool isAdvancedVisible() const noexcept { return advancedVisible; }

        juce::String helpText() const { return help.getText(); }
        juce::String latencyText() const { return latency.getText(); }
        juce::TextButton& listenButton (int mode) noexcept { return listenButtons[static_cast<std::size_t> (mode)]; }
        juce::TextButton& setButton (int set) noexcept { return setButtons[static_cast<std::size_t> (set)]; }
        juce::TextButton& undoControl() noexcept { return undoButton; }
        juce::TextButton& redoControl() noexcept { return redoButton; }
        juce::TextButton& copyControl() noexcept { return copyButton; }
        GainReductionHistory& history() noexcept { return grHistory; }
        juce::Component& costReadouts() noexcept { return costHover; }
        juce::ComboBox& styleBox() noexcept { return style; }

        /** The presets the Presets menu lists (tests point it at a folder of their own). */
        PresetStore& presetStore() noexcept { return presets; }
        void loadPreset (const juce::String& name);
        /** Shows the box to type a preset's name in, where the style's explanation is. */
        void beginNamingPreset();
        juce::TextEditor& presetNameBox() noexcept { return presetName; }
        juce::String styleText() const { return styleExplanation.getText(); }

        /** Updates meters, markers and status now (the timer does it 30 times a second). */
        void refresh() { timerCallback(); }

        /** One-line explanations, by parameter ID (also used for the help bar). */
        static juce::String explanationFor (const juce::String& parameterId);

        /** Version and build string shown in the bottom-right corner. */
        static juce::String buildLabel();

    private:
        void timerCallback() override;
        Knob& addKnob (const char* id, const juce::String& name, bool advanced);
        void addCombo (juce::ComboBox&, const char* id, std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>&);
        void setListenMode (int mode);
        void updateEffectiveMarkers();
        void updateInactiveControls();
        void updateStyleBox();
        void showPresetMenu();
        void finishNamingPreset (bool save);
        void layoutKnobRow (juce::Rectangle<int> area, const std::vector<juce::String>& ids);

        KeelProcessor& processor;
        KeelLookAndFeel lookAndFeel;

        std::map<juce::String, std::unique_ptr<Knob>> knobs;
        std::map<juce::String, juce::Component*> controls;
        std::vector<juce::String> advancedIds;

        std::array<juce::TextButton, 3> listenButtons { juce::TextButton { "Output" }, juce::TextButton { "Compare" }, juce::TextButton { "Delta" } };
        juce::ComboBox preview, oversampling, truePeakGrid;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> previewAttachment, oversamplingAttachment, gridAttachment;
        juce::Slider previewTarget { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> previewTargetAttachment;
        juce::ToggleButton truePeak { "True peak" }, ditherShaping { "Shaped" }, finePeaks { "Fine peaks" }, tightTruePeak { "Tight" }, dcFilter { "DC filter" }, exactClip { "Exact clip" };
        juce::ToggleButton keyInput { "KEY INPUT" }, aim { "Aim" }, keyLowEnd { "Key low end" };
        juce::Slider aimTarget { juce::Slider::LinearBar, juce::Slider::TextBoxBelow };
        std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> aimAttachment;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> aimTargetAttachment;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> keyInputAttachment, keyLowEndAttachment;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> truePeakAttachment, shapingAttachment, finePeaksAttachment, tightAttachment, dcFilterAttachment, exactClipAttachment;
        juce::ComboBox dither, ditherShape, style, deliveryCheck, codecPreview;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> ditherAttachment, ditherShapeAttachment, deliveryAttachment, codecAttachment;
        // The Delivery Check's Custom figures, shown only when Custom is chosen.
        std::array<juce::Slider, 3> customDelivery;
        std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>, 3> customDeliveryAttachments;
        juce::Label styleExplanation;
        PresetStore presets;
        juce::TextButton presetButton { "Presets" };
        juce::TextEditor presetName;
        juce::String replaceName; // Enter again to replace this one
        juce::TextButton advancedButton { "Advanced" }, resetButton { "Reset" };
        juce::TextButton undoButton { "Undo" }, redoButton { "Redo" }, copyButton { "Copy" };
        std::array<juce::TextButton, 2> setButtons { juce::TextButton { "A" }, juce::TextButton { "B" } };
        juce::Label latency, listenStatus, warning, help;
        GainReductionHistory grHistory;
        juce::Component costHover; // transparent: carries the readouts' help text

        static constexpr int readoutRows = 5, readoutRowHeight = 19;

        juce::Rectangle<int> meterArea, readoutArea, advancedArea;
        std::array<juce::Rectangle<int>, 5> groupAreas; // the last, Key, is titled by its switch
        bool advancedVisible = false;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (KeelEditor)
    };
} // namespace keel
