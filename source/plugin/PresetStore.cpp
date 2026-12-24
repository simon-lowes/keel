#include "PresetStore.h"

namespace keel
{
    juce::File PresetStore::defaultFolder()
    {
        auto base = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory);
       #if JUCE_MAC
        base = base.getChildFile ("Application Support"); // JUCE gives ~/Library
       #endif
        return base.getChildFile ("Keel").getChildFile ("Presets");
    }

    juce::StringArray PresetStore::names() const
    {
        juce::StringArray found;
        for (const auto& file : folder.findChildFiles (juce::File::findFiles, false, juce::String ("*") + extension))
            found.add (file.getFileNameWithoutExtension());
        found.sortNatural();
        return found;
    }

    juce::String PresetStore::usableName (const juce::String& typed)
    {
        // Leading dots would hide the file; Windows drops trailing ones.
        auto name = juce::File::createLegalFileName (typed.trim()).substring (0, 80).trim().trimCharactersAtStart (".").trimCharactersAtEnd (".").trim();

        // Names Windows keeps for devices, whatever follows a dot.
        const auto stem = name.upToFirstOccurrenceOf (".", false, false).trim().toUpperCase();
        const bool numbered = stem.length() == 4 && (stem.startsWith ("COM") || stem.startsWith ("LPT")) && juce::CharacterFunctions::isDigit (stem[3]);
        if (numbered || stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL")
            name = "Preset " + name;
        return name;
    }

    bool PresetStore::save (const juce::String& name, const juce::XmlElement& preset) const
    {
        if (usableName (name).isEmpty() || folder.createDirectory().failed())
            return false;
        return preset.writeTo (fileFor (name)); // through a temporary file, so a failure leaves the old one
    }

    std::unique_ptr<juce::XmlElement> PresetStore::load (const juce::String& name) const
    {
        const auto file = fileFor (name);
        if (usableName (name).isEmpty() || ! file.existsAsFile() || file.getSize() > 1 << 20) // a preset is a few kilobytes
            return {};
        // JUCE reads what it can of a file cut short; half a preset isn't one.
        const auto text = file.loadFileAsString().trimEnd();
        juce::XmlDocument document (text);
        auto preset = document.getDocumentElement();
        if (preset == nullptr || ! preset->hasTagName (tag) || document.getLastParseError().isNotEmpty() || ! text.endsWithChar ('>'))
            return {};
        return preset;
    }
} // namespace keel
