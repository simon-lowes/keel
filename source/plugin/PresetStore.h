#pragma once

#include <juce_core/juce_core.h>

namespace keel
{
    /** The user's presets: one small XML file each, in one folder, named as the preset.

        Reading and writing files, so message thread only. */
    class PresetStore
    {
    public:
        /** Application Support/Keel/Presets on macOS, %APPDATA%\Keel\Presets on Windows,
            ~/.config/Keel/Presets on Linux. */
        static juce::File defaultFolder();

        explicit PresetStore (juce::File where = defaultFolder()) : folder (std::move (where)) {}

        /** Every preset's name, in the order a person would sort them. */
        juce::StringArray names() const;

        /** A name as it can be saved: no characters a file system refuses; empty if nothing is left. */
        static juce::String usableName (const juce::String& typed);

        bool exists (const juce::String& name) const { return fileFor (name).existsAsFile(); }

        /** Writes (or replaces) a preset; false if it couldn't, with any earlier one intact. */
        bool save (const juce::String& name, const juce::XmlElement&) const;

        /** Null if it's missing or isn't a preset. */
        std::unique_ptr<juce::XmlElement> load (const juce::String& name) const;

        const juce::File& getFolder() const noexcept { return folder; }

        static constexpr const char* extension = ".keelpreset";
        static constexpr const char* tag = "KeelPreset";

    private:
        juce::File fileFor (const juce::String& name) const { return folder.getChildFile (usableName (name) + extension); }

        juce::File folder;
    };
} // namespace keel
