#include "EditorWindow.h"

#include "PluginProcessor.h"

namespace keel
{
    EditorWindow::EditorWindow (KeelProcessor& p) : AudioProcessorEditor (p), keelProcessor (p), content (p)
    {
        addAndMakeVisible (content);
        setConstrainer (&limits);
        setResizable (true, true);
        fitToContent (p.interfaceScale.load());
    }

    void EditorWindow::fitToContent (double wanted)
    {
        const double scaleNow = juce::jlimit (minimumScale, maximumScale, wanted);
        laidOutHeight = content.getHeight();
        const auto at = [] (int length, double by) { return juce::roundToInt (length * by); };

        limits.setSizeLimits (at (KeelEditor::editorWidth, minimumScale), at (laidOutHeight, minimumScale),
                              at (KeelEditor::editorWidth, maximumScale), at (laidOutHeight, maximumScale));
        limits.setFixedAspectRatio (static_cast<double> (KeelEditor::editorWidth) / laidOutHeight);
        setSize (at (KeelEditor::editorWidth, scaleNow), at (laidOutHeight, scaleNow));
    }

    void EditorWindow::paint (juce::Graphics& g)
    {
        g.fillAll (colours::background); // a rounded pixel at the edge
    }

    void EditorWindow::resized()
    {
        if (laidOutHeight == 0 || getWidth() <= 0 || getHeight() <= 0)
            return; // not sized yet

        // A host may ask for any shape: the interface keeps its own and always fits inside.
        const double fit = juce::jmin (scale(), static_cast<double> (getHeight()) / laidOutHeight);
        // Within half a pixel of the width's scale, the height only rounded.
        const double drawn = std::abs (fit - scale()) * laidOutHeight <= 1.0 ? scale() : fit;
        content.setTransform (juce::AffineTransform::scale (static_cast<float> (drawn)));
        keelProcessor.interfaceScale = static_cast<float> (drawn);
    }

    void EditorWindow::childBoundsChanged (juce::Component* child)
    {
        if (child == &content && laidOutHeight > 0 && content.getHeight() != laidOutHeight)
            fitToContent (keelProcessor.interfaceScale.load());
    }
} // namespace keel
