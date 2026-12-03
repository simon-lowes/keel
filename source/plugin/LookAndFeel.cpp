#include "LookAndFeel.h"

namespace keel
{
    KeelLookAndFeel::KeelLookAndFeel()
    {
        setColour (juce::ResizableWindow::backgroundColourId, colours::background);
        setColour (juce::Slider::textBoxTextColourId, colours::text);
        setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
        setColour (juce::Slider::trackColourId, colours::accent);
        setColour (juce::Slider::backgroundColourId, colours::outline);
        setColour (juce::Slider::thumbColourId, colours::text);
        setColour (juce::Label::textColourId, colours::text);
        setColour (juce::ComboBox::backgroundColourId, colours::panel);
        setColour (juce::ComboBox::outlineColourId, colours::outline);
        setColour (juce::ComboBox::textColourId, colours::text);
        setColour (juce::ComboBox::arrowColourId, colours::dimText);
        setColour (juce::PopupMenu::backgroundColourId, colours::panel);
        setColour (juce::PopupMenu::textColourId, colours::text);
        setColour (juce::PopupMenu::highlightedBackgroundColourId, colours::accent.withAlpha (0.3f));
        setColour (juce::TextButton::buttonColourId, colours::panel);
        setColour (juce::TextButton::buttonOnColourId, colours::accent.withAlpha (0.85f));
        setColour (juce::TextButton::textColourOffId, colours::text);
        setColour (juce::TextButton::textColourOnId, colours::background);
        setColour (juce::ToggleButton::textColourId, colours::text);
        setColour (juce::ToggleButton::tickColourId, colours::accent);
        setColour (juce::ToggleButton::tickDisabledColourId, colours::dimText);
    }

    void KeelLookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height, float sliderPos,
                                            float startAngle, float endAngle, juce::Slider& slider)
    {
        const auto bounds = juce::Rectangle<int> (x, y, width, height).toFloat().reduced (4.0f);
        const auto radius = juce::jmin (bounds.getWidth(), bounds.getHeight()) * 0.5f;
        const auto centre = bounds.getCentre();
        const auto line = juce::jmax (2.5f, radius * 0.12f);
        const auto arcRadius = radius - line * 0.5f;
        const auto angleAt = [&] (double proportion) { return startAngle + static_cast<float> (proportion) * (endAngle - startAngle); };
        const auto angle = angleAt (sliderPos);

        juce::Path track;
        track.addCentredArc (centre.x, centre.y, arcRadius, arcRadius, 0.0f, startAngle, endAngle, true);
        g.setColour (colours::outline);
        g.strokePath (track, juce::PathStrokeType (line, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        // Bipolar controls (range through zero) fill from the middle.
        const auto range = slider.getRange();
        const auto bipolar = range.getStart() < 0.0 && range.getEnd() > 0.0;
        const auto fromAngle = bipolar ? angleAt (slider.valueToProportionOfLength (0.0)) : startAngle;

        juce::Path value;
        value.addCentredArc (centre.x, centre.y, arcRadius, arcRadius, 0.0f, juce::jmin (fromAngle, angle), juce::jmax (fromAngle, angle), true);
        g.setColour (slider.isEnabled() ? colours::accent : colours::dimText);
        g.strokePath (value, juce::PathStrokeType (line, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        // Where the macros have taken this control: a thin outer arc to a dot.
        if (const auto* effective = slider.getProperties().getVarPointer (effectiveProperty))
        {
            const auto effectiveAngle = angleAt (static_cast<double> (*effective));
            const auto outer = arcRadius + line * 0.9f;
            juce::Path moved;
            moved.addCentredArc (centre.x, centre.y, outer, outer, 0.0f, juce::jmin (angle, effectiveAngle), juce::jmax (angle, effectiveAngle), true);
            g.setColour (colours::effective);
            g.strokePath (moved, juce::PathStrokeType (juce::jmax (1.5f, line * 0.4f)));
            const auto dot = centre.getPointOnCircumference (outer, effectiveAngle);
            g.fillEllipse (juce::Rectangle<float> (line, line).withCentre (dot));
        }

        const auto knob = radius * 0.62f;
        g.setColour (colours::panel.brighter (0.08f));
        g.fillEllipse (juce::Rectangle<float> (knob * 2.0f, knob * 2.0f).withCentre (centre));

        const juce::Point<float> tip (centre.x + std::sin (angle) * knob * 0.78f, centre.y - std::cos (angle) * knob * 0.78f);
        g.setColour (colours::text);
        g.drawLine ({ centre.getPointOnCircumference (knob * 0.2f, angle), tip }, juce::jmax (1.5f, line * 0.6f));
    }

    void KeelLookAndFeel::drawButtonBackground (juce::Graphics& g, juce::Button& button, const juce::Colour& colour,
                                                bool highlighted, bool down)
    {
        auto bounds = button.getLocalBounds().toFloat().reduced (0.5f);
        auto fill = button.getToggleState() ? findColour (juce::TextButton::buttonOnColourId) : colour;
        if (down)
            fill = fill.brighter (0.15f);
        else if (highlighted)
            fill = fill.brighter (0.07f);

        g.setColour (fill);
        g.fillRoundedRectangle (bounds, 4.0f);
        g.setColour (colours::outline);
        g.drawRoundedRectangle (bounds, 4.0f, 1.0f);
    }
} // namespace keel
