#include "Parameters.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "PresetStore.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <map>

namespace
{
    /** A folder of the test's own, removed afterwards. */
    struct Folder
    {
        juce::File root = juce::File::createTempFile ("keel-presets");
        ~Folder() { root.deleteRecursively(); }
    };

    using Values = std::map<juce::String, float>;

    Values snapshot (keel::KeelProcessor& p, bool covered)
    {
        Values values;
        for (auto* parameter : p.getParameters())
        {
            const auto id = dynamic_cast<juce::AudioProcessorParameterWithID*> (parameter)->getParameterID();
            if (keel::SettingsHistory::covers (id) == covered)
                values[id] = p.parameters.getRawParameterValue (id)->load();
        }
        return values;
    }

    /** To one part in a million: JUCE holds parameters as 0 to 1, which can move a last digit. */
    void checkSame (const Values& a, const Values& b)
    {
        REQUIRE (a.size() == b.size());
        for (const auto& [id, v] : a)
        {
            INFO (id << ": " << v << " and " << b.at (id));
            CHECK (std::abs (v - b.at (id)) <= 1.0e-6f * juce::jmax (1.0f, std::abs (v)));
        }
    }

    void scramble (keel::KeelProcessor& p, int seed)
    {
        juce::Random random (seed);
        for (auto* parameter : p.getParameters())
            parameter->setValueNotifyingHost (random.nextFloat());
    }
}

TEST_CASE ("A preset brings every setting back in one undo step and leaves listening alone", "[plugin][presets]")
{
    Folder folder;
    const keel::PresetStore store (folder.root);
    CHECK (store.names().isEmpty()); // before the folder exists

    keel::KeelProcessor p;
    scramble (p, 11);
    const auto wanted = snapshot (p, true);
    REQUIRE (store.save ("Loud master", *p.settingsHistory.toPreset()));

    keel::KeelProcessor q;
    scramble (q, 12);
    const auto before = snapshot (q, true), listening = snapshot (q, false);
    const auto preset = store.load ("Loud master");
    REQUIRE (preset != nullptr);
    q.settingsHistory.applyPreset (*preset);
    checkSame (snapshot (q, true), wanted);
    checkSame (snapshot (q, false), listening);

    q.settingsHistory.undo();
    checkSame (snapshot (q, true), before);
    CHECK_FALSE (q.settingsHistory.canUndo());
}

TEST_CASE ("Settings a preset lacks or spoils go to their defaults", "[plugin][presets]")
{
    keel::KeelProcessor p;
    const auto defaults = snapshot (p, true);
    scramble (p, 13);
    auto preset = p.settingsHistory.toPreset();
    int i = 0;
    for (auto* saved : preset->getChildIterator())
        switch (i++ % 3)
        {
            case 0: saved->setAttribute ("value", "nan"); break;
            case 1: saved->setAttribute ("value", ""); break;
            default: saved->setAttribute ("id", "gone"); break;
        }
    p.settingsHistory.applyPreset (*preset);
    checkSame (snapshot (p, true), defaults);

    // Far out of range: held at the end of it.
    preset = p.settingsHistory.toPreset();
    preset->getChildByAttribute ("id", keel::ids::input)->setAttribute ("value", "1000");
    p.settingsHistory.applyPreset (*preset);
    CHECK (std::abs (p.parameters.getRawParameterValue (keel::ids::input)->load() - 24.0f) < 1.0e-4f);
}

TEST_CASE ("Preset names are made safe for every file system and stay in the folder", "[plugin][presets]")
{
    using keel::PresetStore;
    CHECK (PresetStore::usableName ("  My master  ") == "My master");
    CHECK (PresetStore::usableName ("../../etc/passwd").containsAnyOf ("/\\") == false);
    CHECK (PresetStore::usableName ("../x").startsWithChar ('.') == false);
    CHECK (PresetStore::usableName ("a:b*c?\"<>|").containsAnyOf (":*?\"<>|") == false);
    CHECK (PresetStore::usableName ("con") == "Preset con");
    CHECK (PresetStore::usableName ("LPT1.old") == "Preset LPT1.old");
    CHECK (PresetStore::usableName ("Contour") == "Contour");
    CHECK (PresetStore::usableName ("ends...") == "ends");
    CHECK (PresetStore::usableName (" . ").isEmpty());
    CHECK (PresetStore::usableName (juce::String::repeatedString ("x", 500)).length() <= 80);

    Folder folder;
    const PresetStore store (folder.root);
    keel::KeelProcessor p;
    CHECK_FALSE (store.save ("...", *p.settingsHistory.toPreset()));
    REQUIRE (store.save ("../outside", *p.settingsHistory.toPreset()));
    CHECK (folder.root.findChildFiles (juce::File::findFiles, false).size() == 1);

    for (const char* name : { "Mix 10", "Mix 2", "alpha" })
        REQUIRE (store.save (name, *p.settingsHistory.toPreset()));
    const auto names = store.names();
    CHECK (names.indexOf ("Mix 2") < names.indexOf ("Mix 10"));
}

TEST_CASE ("Files that aren't presets are refused", "[plugin][presets]")
{
    Folder folder;
    const keel::PresetStore store (folder.root);
    REQUIRE (folder.root.createDirectory().wasOk());
    const auto put = [&] (const char* text) { return folder.root.getChildFile ("x.keelpreset").replaceWithText (text); };
    CHECK (store.load ("x") == nullptr);
    for (const char* text : { "", "not xml", "<Other/>", "<KeelPreset" })
    {
        INFO (text);
        REQUIRE (put (text));
        CHECK (store.load ("x") == nullptr);
    }
    REQUIRE (put ("<KeelPreset version=\"1\"/>"));
    CHECK (store.load ("x") != nullptr);

    // A real preset cut short anywhere is refused, not half loaded.
    keel::KeelProcessor p;
    const auto whole = p.settingsHistory.toPreset()->toString().trimEnd();
    REQUIRE (put (whole.toRawUTF8()));
    CHECK (store.load ("x") != nullptr);
    for (int length = 0; length < whole.length(); length += 7)
    {
        INFO (length << " of " << whole.length());
        REQUIRE (put (whole.substring (0, length).toRawUTF8()));
        CHECK (store.load ("x") == nullptr);
    }
}

TEST_CASE ("The interface saves a preset by name, asks before replacing, and loads it", "[plugin][presets][editor]")
{
    Folder folder;
    keel::KeelProcessor p;
    keel::KeelEditor editor (p);
    editor.presetStore() = keel::PresetStore (folder.root);
    auto* input = p.parameters.getParameter (keel::ids::input);
    auto& box = editor.presetNameBox();

    CHECK_FALSE (box.isVisible());
    const auto saveAs = [&] (const char* name)
    {
        editor.beginNamingPreset();
        CHECK (box.isVisible());
        box.setText (name, true);
        box.onReturnKey();
    };

    input->setValueNotifyingHost (0.25f);
    saveAs ("One");
    CHECK_FALSE (box.isVisible());
    CHECK (editor.presetStore().names() == juce::StringArray ("One"));

    input->setValueNotifyingHost (0.75f);
    saveAs ("One");
    CHECK (box.isVisible()); // it exists: nothing written yet
    CHECK (editor.helpText().contains ("already exists"));
    editor.loadPreset ("One");
    CHECK (std::abs (input->getValue() - 0.25f) < 1.0e-5f);

    input->setValueNotifyingHost (0.75f);
    box.onReturnKey(); // Enter again replaces it
    CHECK_FALSE (box.isVisible());
    input->setValueNotifyingHost (0.0f);
    editor.loadPreset ("One");
    CHECK (std::abs (input->getValue() - 0.75f) < 1.0e-5f);

    editor.beginNamingPreset();
    box.onReturnKey(); // no name: waits
    CHECK (box.isVisible());
    box.onEscapeKey();
    CHECK_FALSE (box.isVisible());

    editor.loadPreset ("Missing");
    CHECK (editor.helpText().contains ("Couldn't load"));
}
