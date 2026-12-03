#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <vector>

namespace keel
{
    /** Keel's styles: original starting points, each a set of detailed settings
        with a one-line explanation. Choosing one sets the timing, low-end,
        detection, stereo and clipper controls and returns the macros to neutral;
        input, ceiling, true peak, oversampling, dither and listening are left
        alone.

        Once v0.1 ships, a style is never retuned (sessions store parameter
        values, not styles, so they're safe anyway; this keeps a style's name
        meaning one sound). New sounds arrive as new styles, appended.
    */
    struct Style
    {
        juce::String name;
        juce::String explanation;
        std::vector<std::pair<const char*, float>> values; // parameter ID, value in its own units
    };

    const std::vector<Style>& styles();

    /** Every parameter a style sets (the same for all styles, so switching is complete). */
    const std::vector<const char*>& styleParameterIds();

    /** Sets the parameters as the host would see a user do it (one gesture each). */
    void applyStyle (const Style&, juce::AudioProcessorValueTreeState&);

    /** Name of the style the parameters match exactly, or an empty string. */
    juce::String matchingStyle (juce::AudioProcessorValueTreeState&);
} // namespace keel
