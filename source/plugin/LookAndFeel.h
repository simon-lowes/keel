#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace keel
{
    /** Keel's own look: cool off-white on deep ink, an ice-blue accent for what you set
        and amber for what the limiter does. */
    namespace colours
    {
        inline const juce::Colour background { 0xff101317 };
        inline const juce::Colour panel { 0xff181d24 };
        inline const juce::Colour outline { 0xff2a313b };
        inline const juce::Colour text { 0xffe6e9ee };
        inline const juce::Colour dimText { 0xff8a93a1 };
        inline const juce::Colour accent { 0xff7fb8d9 };    // ice blue: controls
        inline const juce::Colour effective { 0xffe9c46a }; // where a macro has moved a control
        inline const juce::Colour reduction { 0xffe3a34f }; // amber: gain reduction
        inline const juce::Colour warning { 0xffe0605a };
    }

    /** Component property naming a control's one-line explanation. */
    inline const juce::Identifier helpProperty { "keelHelp" };

    /** Slider property: where the macros have moved this control (0..1 of its length). */
    inline const juce::Identifier effectiveProperty { "keelEffective" };

    class KeelLookAndFeel final : public juce::LookAndFeel_V4
    {
    public:
        KeelLookAndFeel();

        void drawRotarySlider (juce::Graphics&, int x, int y, int width, int height, float sliderPos,
                               float startAngle, float endAngle, juce::Slider&) override;

        void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour&, bool highlighted, bool down) override;

        juce::Font getComboBoxFont (juce::ComboBox&) override { return juce::FontOptions (13.0f); }
        juce::Font getTextButtonFont (juce::TextButton&, int) override { return juce::FontOptions (13.0f); }
        juce::Font getLabelFont (juce::Label&) override { return juce::FontOptions (12.5f); }
    };
} // namespace keel
