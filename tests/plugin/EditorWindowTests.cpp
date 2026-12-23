#include "EditorWindow.h"
#include "Parameters.h"
#include "PluginProcessor.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

using Catch::Matchers::WithinAbs;
using keel::EditorWindow;
using keel::KeelEditor;

namespace
{
    std::unique_ptr<EditorWindow> open (keel::KeelProcessor& p)
    {
        std::unique_ptr<juce::AudioProcessorEditor> made (p.createEditor());
        auto* window = dynamic_cast<EditorWindow*> (made.get());
        REQUIRE (window != nullptr);
        made.release();
        return std::unique_ptr<EditorWindow> (window);
    }

    /** The interface as drawn lies inside the window. */
    void checkFits (EditorWindow& window)
    {
        const auto drawn = window.editor().getBoundsInParent(); // after its transform
        CHECK (drawn.getX() == 0);
        CHECK (drawn.getY() == 0);
        CHECK (drawn.getRight() <= window.getWidth() + 1);
        CHECK (drawn.getBottom() <= window.getHeight() + 1);
    }

    juce::MemoryBlock saved (keel::KeelProcessor& p)
    {
        juce::MemoryBlock state;
        p.getStateInformation (state);
        return state;
    }

    std::unique_ptr<juce::XmlElement> xml (const juce::MemoryBlock& state)
    {
        return juce::AudioProcessor::getXmlFromBinary (state.getData(), static_cast<int> (state.getSize()));
    }
}

TEST_CASE ("The window opens at 100 % and is as large as the interface", "[plugin][editor][window]")
{
    keel::KeelProcessor p;
    auto window = open (p);
    CHECK (window->isResizable());
    CHECK (window->getWidth() == KeelEditor::editorWidth);
    CHECK (window->getHeight() == KeelEditor::compactHeight);

    window->editor().setAdvancedVisible (true);
    CHECK (window->getWidth() == KeelEditor::editorWidth);
    CHECK (window->getHeight() == KeelEditor::advancedHeight);
    window->editor().setAdvancedVisible (false);
    CHECK (window->getHeight() == KeelEditor::compactHeight);
}

TEST_CASE ("Resizing scales the interface, keeps its proportions and stays within limits", "[plugin][editor][window]")
{
    keel::KeelProcessor p;
    auto window = open (p);

    for (int width : { 700, 705, 811, 940, 1200, 1333, 1880, 100, 5000 })
    {
        INFO ("asked for width " << width);
        window->setBoundsConstrained ({ 0, 0, width, window->getHeight() });
        const double scale = window->scale();
        CHECK (scale >= EditorWindow::minimumScale - 0.001);
        CHECK (scale <= EditorWindow::maximumScale + 0.001);
        CHECK_THAT (window->getHeight(), WithinAbs (KeelEditor::compactHeight * scale, 1.0));
        CHECK (window->editor().getWidth() == KeelEditor::editorWidth); // laid out as ever
        checkFits (*window);

        // Advanced opens at the same scale, and closing it comes back to the same size.
        const auto before = window->getLocalBounds();
        window->editor().setAdvancedVisible (true);
        CHECK_THAT (window->scale(), WithinAbs (scale, 0.001));
        CHECK_THAT (window->getHeight(), WithinAbs (KeelEditor::advancedHeight * scale, 1.0));
        checkFits (*window);
        window->editor().setAdvancedVisible (false);
        CHECK (window->getLocalBounds() == before);
    }
}

TEST_CASE ("A host that ignores the proportions still gets the whole interface", "[plugin][editor][window]")
{
    keel::KeelProcessor p;
    auto window = open (p);
    window->setSize (1600, 500);
    checkFits (*window);
    window->setSize (800, 900);
    checkFits (*window);
}

TEST_CASE ("Clicks land on the right control at any scale", "[plugin][editor][window]")
{
    keel::KeelProcessor p;
    auto window = open (p);
    window->setVisible (true); // hidden components take no clicks
    for (int width : { 705, 940, 1880 })
    {
        window->setBoundsConstrained ({ 0, 0, width, window->getHeight() });
        auto& button = window->editor().listenButton (1);
        const auto centre = window->getLocalPoint (&button, button.getLocalBounds().getCentre());
        CHECK (window->getComponentAt (centre) == &button);
    }
}

TEST_CASE ("The window's size is kept in the session, and written only when it isn't 100 %", "[plugin][editor][window][state]")
{
    keel::KeelProcessor p;
    {
        auto window = open (p);
        CHECK_FALSE (xml (saved (p))->hasAttribute ("interfaceScale"));
        window->setBoundsConstrained ({ 0, 0, 1410, window->getHeight() });
    }
    CHECK (open (p)->getWidth() == 1410); // closed and opened again

    keel::KeelProcessor q;
    const auto state = saved (p);
    q.setStateInformation (state.getData(), static_cast<int> (state.getSize()));
    CHECK (open (q)->getWidth() == 1410);

    for (const char* damaged : { "nan", "-3", "1e99", "wide" })
    {
        INFO (damaged);
        auto broken = xml (state);
        broken->setAttribute ("interfaceScale", damaged);
        juce::MemoryBlock block;
        juce::AudioProcessor::copyXmlToBinary (*broken, block);
        q.setStateInformation (block.getData(), static_cast<int> (block.getSize()));
        const int width = open (q)->getWidth();
        CHECK (width >= 705);
        CHECK (width <= 1880);
    }

    // An older session, without it, opens at 100 %.
    auto old = xml (state);
    old->removeAttribute ("interfaceScale");
    juce::MemoryBlock block;
    juce::AudioProcessor::copyXmlToBinary (*old, block);
    q.setStateInformation (block.getData(), static_cast<int> (block.getSize()));
    CHECK (open (q)->getWidth() == KeelEditor::editorWidth);
}

TEST_CASE ("The undo keys work wherever the focus is", "[plugin][editor][window][history]")
{
    keel::KeelProcessor p;
    auto window = open (p);
    auto* input = p.parameters.getParameter (keel::ids::input);
    input->beginChangeGesture();
    input->setValueNotifyingHost (0.5f);
    input->endChangeGesture();
    CHECK (window->keyPressed (juce::KeyPress ('z', juce::ModifierKeys::commandModifier, 0)));
    CHECK (input->getValue() < 0.01f);
}

TEST_CASE ("Window snapshots (run by hand: writes keel-window-75.png and keel-window-150.png)", "[.snapshot]")
{
    keel::KeelProcessor p;
    auto window = open (p);
    for (int percent : { 75, 150 })
    {
        window->setBoundsConstrained ({ 0, 0, KeelEditor::editorWidth * percent / 100, window->getHeight() });
        const auto image = window->createComponentSnapshot (window->getLocalBounds());
        const auto file = juce::File::getCurrentWorkingDirectory().getChildFile ("keel-window-" + juce::String (percent) + ".png");
        file.deleteFile();
        juce::FileOutputStream stream (file);
        juce::PNGImageFormat().writeImageToStream (image, stream);
    }
}
