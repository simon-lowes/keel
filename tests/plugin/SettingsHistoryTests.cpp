#include "Parameters.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "Styles.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <map>

namespace
{
    void set (keel::KeelProcessor& p, const char* id, float value)
    {
        auto* parameter = p.parameters.getParameter (id);
        parameter->beginChangeGesture();
        parameter->setValueNotifyingHost (parameter->convertTo0to1 (value));
        parameter->endChangeGesture();
    }

    float value (keel::KeelProcessor& p, const char* id) { return p.parameters.getRawParameterValue (id)->load(); }

    using Values = std::map<juce::String, float>;

    /** Equal to one part in a million: JUCE holds every parameter as 0 to 1, so any host or
        control that sets one can move its last digit (50 reads back as 49.999996). */
    bool same (float a, float b) { return std::abs (a - b) <= 1.0e-6f * juce::jmax (1.0f, std::abs (a), std::abs (b)); }

    bool same (const Values& a, const Values& b)
    {
        return a.size() == b.size()
            && std::all_of (a.begin(), a.end(), [&b] (const auto& v) { return b.count (v.first) == 1 && same (v.second, b.at (v.first)); });
    }

    /** Every parameter's value in its own units. */
    Values snapshot (keel::KeelProcessor& p)
    {
        Values values;
        for (auto* parameter : p.getParameters())
        {
            const auto id = dynamic_cast<juce::AudioProcessorParameterWithID*> (parameter)->getParameterID();
            values[id] = p.parameters.getRawParameterValue (id)->load();
        }
        return values;
    }

    /** Moves every parameter somewhere else in its range. */
    void scramble (keel::KeelProcessor& p, int seed)
    {
        juce::Random random (seed);
        for (auto* parameter : p.getParameters())
        {
            parameter->beginChangeGesture();
            parameter->setValueNotifyingHost (random.nextFloat());
            parameter->endChangeGesture();
        }
    }

    std::unique_ptr<juce::XmlElement> savedXml (keel::KeelProcessor& p)
    {
        juce::MemoryBlock state;
        p.getStateInformation (state);
        return juce::AudioProcessor::getXmlFromBinary (state.getData(), static_cast<int> (state.getSize()));
    }

    void loadXml (keel::KeelProcessor& p, const juce::XmlElement& xml)
    {
        juce::MemoryBlock state;
        juce::AudioProcessor::copyXmlToBinary (xml, state);
        p.setStateInformation (state.getData(), static_cast<int> (state.getSize()));
    }
}

TEST_CASE ("Undo and redo step through changes and put values back", "[plugin][history]")
{
    keel::KeelProcessor p;
    auto& history = p.settingsHistory;
    CHECK_FALSE (history.canUndo());
    CHECK_FALSE (history.canRedo());

    std::vector<Values> states { snapshot (p) };
    set (p, keel::ids::input, 6.3f);
    states.push_back (snapshot (p));
    set (p, keel::ids::release, 73.0f);
    states.push_back (snapshot (p));
    set (p, keel::ids::truePeak, 0.0f);
    states.push_back (snapshot (p));

    for (std::size_t i = states.size() - 1; i-- > 0;)
    {
        REQUIRE (history.canUndo());
        history.undo();
        CHECK (same (snapshot (p), states[i]));
    }
    CHECK_FALSE (history.canUndo());
    for (std::size_t i = 1; i < states.size(); ++i)
    {
        REQUIRE (history.canRedo());
        history.redo();
        CHECK (same (snapshot (p), states[i]));
    }
    CHECK_FALSE (history.canRedo());

    // A new change after an undo drops what could have been redone.
    history.undo();
    set (p, keel::ids::ceiling, -2.0f);
    CHECK_FALSE (history.canRedo());
}

TEST_CASE ("Undoing every change restores any starting point", "[plugin][history]")
{
    keel::KeelProcessor p;
    scramble (p, 1);
    keel::KeelProcessor q;
    loadXml (q, *savedXml (p));
    const auto start = snapshot (q);
    CHECK_FALSE (q.settingsHistory.canUndo()); // a loaded session starts afresh

    scramble (q, 2);
    while (q.settingsHistory.canUndo())
        q.settingsHistory.undo();
    for (const auto& [id, v] : snapshot (q))
        if (keel::SettingsHistory::covers (id))
        {
            INFO (id);
            CHECK (same (v, start.at (id)));
        }
}

TEST_CASE ("Automation, Aim's moves and listening leave no undo step", "[plugin][history]")
{
    keel::KeelProcessor p;
    auto& history = p.settingsHistory;

    // As a host plays automation back: no gesture.
    auto* release = p.parameters.getParameter (keel::ids::release);
    release->setValueNotifyingHost (0.9f);
    CHECK_FALSE (history.canUndo());

    for (const char* id : { keel::ids::listen, keel::ids::preview, keel::ids::previewTarget, keel::ids::deliveryCheck,
                            keel::ids::deliveryTarget, keel::ids::deliveryTolerance, keel::ids::deliveryPeak })
    {
        INFO (id);
        p.parameters.getParameter (id)->beginChangeGesture();
        p.parameters.getParameter (id)->setValueNotifyingHost (0.77f);
        p.parameters.getParameter (id)->endChangeGesture();
        CHECK_FALSE (history.canUndo());
    }

    // Undoing one control leaves automation on another where it is.
    set (p, keel::ids::ceiling, -3.0f);
    const float automated = 0.2f;
    release->setValueNotifyingHost (automated);
    const float now = value (p, keel::ids::release);
    history.undo();
    CHECK (same (value (p, keel::ids::ceiling), -1.0f));
    CHECK (same (value (p, keel::ids::release), now));
}

TEST_CASE ("Undoing Aim also puts Input back to where it was", "[plugin][history][aim]")
{
    keel::KeelProcessor p;
    set (p, keel::ids::input, 3.0f);
    set (p, keel::ids::aim, 1.0f);
    p.setPlayConfigDetails (2, 2, 48000.0, 480);
    p.prepareToPlay (48000.0, 480);

    juce::AudioBuffer<float> buffer (2, 480);
    juce::MidiBuffer midi;
    juce::Random random (3);
    for (int block = 0; block < 600; ++block)
    {
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 480; ++i)
                buffer.setSample (ch, i, 0.1f * (random.nextFloat() - 0.5f));
        p.processBlock (buffer, midi);
        p.applyAim();
    }
    REQUIRE (value (p, keel::ids::input) > 4.0f);

    p.settingsHistory.undo();
    CHECK (same (value (p, keel::ids::aim), 0.0f));
    CHECK (same (value (p, keel::ids::input), 3.0f));
    p.settingsHistory.undo();
    CHECK (same (value (p, keel::ids::input), 0.0f));
}

TEST_CASE ("A style is one step; quick turns of one knob are one step", "[plugin][history][styles]")
{
    keel::KeelProcessor p;
    keel::KeelEditor editor (p);
    const auto start = snapshot (p);

    editor.styleBox().setSelectedItemIndex (2, juce::sendNotificationSync);
    REQUIRE (! same (snapshot (p), start));
    p.settingsHistory.undo();
    CHECK (same (snapshot (p), start));
    CHECK_FALSE (p.settingsHistory.canUndo());

    for (int notch = 1; notch <= 5; ++notch)
        set (p, keel::ids::release, 50.0f + static_cast<float> (notch));
    p.settingsHistory.undo();
    CHECK (same (snapshot (p), start));

    // After a pause it's a new step, and switches are never merged.
    set (p, keel::ids::release, 60.0f);
    juce::Thread::sleep (static_cast<int> (keel::SettingsHistory::mergeMilliseconds) + 100);
    set (p, keel::ids::release, 70.0f);
    p.settingsHistory.undo();
    CHECK (same (value (p, keel::ids::release), 60.0f));
    set (p, keel::ids::dcFilter, 1.0f);
    set (p, keel::ids::dcFilter, 0.0f);
    p.settingsHistory.undo();
    CHECK (same (value (p, keel::ids::dcFilter), 1.0f));
}

TEST_CASE ("The undo history is bounded", "[plugin][history]")
{
    keel::KeelProcessor p;
    for (int i = 0; i < keel::SettingsHistory::maxSteps + 50; ++i)
        set (p, keel::ids::dcFilter, i % 2 == 0 ? 1.0f : 0.0f);
    int steps = 0;
    for (; p.settingsHistory.canUndo(); ++steps)
        p.settingsHistory.undo();
    CHECK (steps == keel::SettingsHistory::maxSteps);
}

TEST_CASE ("A and B hold their own settings and undo steps", "[plugin][history][ab]")
{
    keel::KeelProcessor p;
    auto& history = p.settingsHistory;
    set (p, keel::ids::input, 5.0f);
    const auto a = snapshot (p);

    history.chooseSet (1);
    CHECK (history.activeSet() == 1);
    CHECK (same (snapshot (p), a)); // B starts as a copy
    CHECK_FALSE (history.canUndo());

    scramble (p, 4);
    auto b = snapshot (p);
    history.chooseSet (0);
    for (const auto& [id, v] : snapshot (p))
    {
        INFO (id);
        // Listening and the Delivery Check stay where they are.
        CHECK (same (v, (keel::SettingsHistory::covers (id) ? a : b).at (id)));
    }
    history.chooseSet (1);
    CHECK (same (snapshot (p), b));

    // Undo in A takes back A's own change.
    history.chooseSet (0);
    history.undo();
    CHECK (same (value (p, keel::ids::input), 0.0f));

    // Copy makes B the same as A.
    history.copyToOther();
    const auto copied = snapshot (p);
    history.chooseSet (1);
    CHECK (same (snapshot (p), copied));
    CHECK_FALSE (history.canUndo());
}

TEST_CASE ("B is saved with the session once used; until then sessions are written as before", "[plugin][history][ab][state]")
{
    keel::KeelProcessor p;
    set (p, keel::ids::input, 5.0f);
    CHECK (savedXml (p)->getChildByName ("OtherSet") == nullptr);

    p.settingsHistory.chooseSet (1);
    scramble (p, 5);
    const auto b = snapshot (p);
    const auto xml = savedXml (p);
    REQUIRE (xml->getChildByName ("OtherSet") != nullptr);

    keel::KeelProcessor q;
    loadXml (q, *xml);
    CHECK (q.settingsHistory.activeSet() == 1);
    CHECK (same (snapshot (q), b));
    q.settingsHistory.chooseSet (0);
    CHECK (same (value (q, keel::ids::input), 5.0f));
    CHECK (same (value (q, keel::ids::release), 50.0f));

    // Loading an older session over it forgets B.
    auto old = std::make_unique<juce::XmlElement> (*xml);
    old->removeChildElement (old->getChildByName ("OtherSet"), true);
    loadXml (q, *old);
    CHECK (q.settingsHistory.activeSet() == 0);
    CHECK (savedXml (q)->getChildByName ("OtherSet") == nullptr);
    CHECK (same (snapshot (q), b));
}

TEST_CASE ("Damaged or partial B settings load as defaults", "[plugin][history][ab][state]")
{
    keel::KeelProcessor p;
    p.settingsHistory.chooseSet (1);
    p.settingsHistory.chooseSet (0);
    auto xml = savedXml (p);
    auto* other = xml->getChildByName ("OtherSet");
    REQUIRE (other != nullptr);
    for (auto* saved : other->getChildIterator())
    {
        const auto id = saved->getStringAttribute ("id");
        if (id == keel::ids::release)
            saved->setAttribute ("value", "nan");
        if (id == keel::ids::attack)
            saved->setAttribute ("value", "1e99");
        if (id == keel::ids::ceiling)
            saved->setAttribute ("id", "gone");
    }

    keel::KeelProcessor q;
    loadXml (q, *xml);
    q.settingsHistory.chooseSet (1);
    CHECK (same (value (q, keel::ids::release), 50.0f));
    CHECK (same (value (q, keel::ids::attack), 1.5f));
    CHECK (same (value (q, keel::ids::ceiling), -1.0f));
}

TEST_CASE ("The editor's undo, redo, A, B and Copy buttons and keys", "[plugin][history][editor]")
{
    keel::KeelProcessor p;
    keel::KeelEditor editor (p);
    editor.refresh();
    CHECK_FALSE (editor.undoControl().isEnabled());
    CHECK_FALSE (editor.redoControl().isEnabled());
    CHECK (editor.setButton (0).getToggleState());

    const juce::KeyPress undoKey ('z', juce::ModifierKeys::commandModifier, 0);
    const juce::KeyPress redoKey ('z', juce::ModifierKeys::commandModifier | juce::ModifierKeys::shiftModifier, 0);
    CHECK_FALSE (editor.keyPressed (undoKey)); // nothing to undo: the host may take it

    set (p, keel::ids::input, 4.0f);
    editor.refresh();
    CHECK (editor.undoControl().isEnabled());
    CHECK (editor.keyPressed (undoKey));
    CHECK (same (value (p, keel::ids::input), 0.0f));
    CHECK (editor.redoControl().isEnabled());
    CHECK (editor.keyPressed (redoKey));
    CHECK (same (value (p, keel::ids::input), 4.0f));

    editor.undoControl().onClick();
    CHECK (same (value (p, keel::ids::input), 0.0f));
    editor.redoControl().onClick();
    editor.setButton (1).onClick();
    CHECK (editor.setButton (1).getToggleState());
    CHECK_FALSE (editor.setButton (0).getToggleState());
    set (p, keel::ids::input, 9.0f);
    editor.copyControl().onClick();
    editor.setButton (0).onClick();
    CHECK (same (value (p, keel::ids::input), 9.0f));
}
