#pragma once

#include "PluginEditor.h"

namespace keel
{
    /** The window a host shows: KeelEditor, laid out at one size and drawn at any scale.

        Drag the corner (or the window's edge, where the host allows it) from 75 % to
        200 %; the proportions stay fixed. Opening Advanced makes the window taller at the
        same scale. The scale is kept in the session (KeelProcessor::interfaceScale). */
    class EditorWindow final : public juce::AudioProcessorEditor
    {
    public:
        explicit EditorWindow (KeelProcessor&);

        void paint (juce::Graphics&) override;
        void resized() override;
        void childBoundsChanged (juce::Component*) override;
        bool keyPressed (const juce::KeyPress& key) override { return content.keyPressed (key); }

        KeelEditor& editor() noexcept { return content; }
        double scale() const noexcept { return static_cast<double> (getWidth()) / KeelEditor::editorWidth; }

        static constexpr double minimumScale = 0.75, maximumScale = 2.0;

    private:
        void fitToContent (double scale);

        KeelProcessor& keelProcessor;
        KeelEditor content;
        juce::ComponentBoundsConstrainer limits;
        int laidOutHeight = 0;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EditorWindow)
    };
} // namespace keel
