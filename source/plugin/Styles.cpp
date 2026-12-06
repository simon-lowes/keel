#include "Styles.h"

#include "Parameters.h"

namespace keel
{
    const std::vector<const char*>& styleParameterIds()
    {
        static const std::vector<const char*> list {
            ids::attack, ids::hold, ids::release, ids::releaseAdapt, ids::ride,
            ids::lowEndHold, ids::lowBandLink, ids::lowWeight, ids::midWeight, ids::highWeight,
            ids::stereoLink, ids::msLink, ids::clipBalance, ids::clipKnee,
            ids::punchDensity, ids::lowEndStability, ids::edge,
        };
        return list;
    }

    const std::vector<Style>& styles()
    {
        // Values in the controls' own units, in styleParameterIds() order:
        // attack ms, hold ms, release ms, adapt %, ride %, low-end hold %, low-band link %,
        // low/mid/high detection dB, stereo link %, M/S link %, clip balance %, clip knee %,
        // then the three macros (always 0).
        auto make = [] (const char* name, const char* explanation, std::initializer_list<float> v)
        {
            Style s { name, explanation, {} };
            auto it = v.begin();
            for (const char* id : styleParameterIds())
                s.values.emplace_back (id, it != v.end() ? *it++ : 0.0f);
            return s;
        };

        static const std::vector<Style> list {
            make ("Clear", "Transparent: catches peaks and otherwise stays out of the way.",
                  { 1.5f, 0.0f, 50.0f, 50.0f, 0.0f, 100.0f, 100.0f, 0.0f, 0.0f, 0.0f, 100.0f, 100.0f, 0.0f, 30.0f }),
            make ("Dense", "Loud and even: a slow ride does much of the work, so the level stays up between hits.",
                  { 2.5f, 2.0f, 25.0f, 70.0f, 40.0f, 100.0f, 100.0f, 0.0f, 0.0f, 0.0f, 100.0f, 100.0f, 15.0f, 40.0f }),
            make ("Punch", "Lets drums hit: a short attack and slow release keep transients standing out.",
                  { 0.6f, 5.0f, 150.0f, 40.0f, 0.0f, 100.0f, 100.0f, 0.0f, 0.0f, 0.0f, 100.0f, 100.0f, 25.0f, 20.0f }),
            make ("Steady Bass", "For heavy low end: bass never pumps or distorts, and stays centred.",
                  { 2.0f, 5.0f, 80.0f, 60.0f, 20.0f, 100.0f, 100.0f, -6.0f, 0.0f, 0.0f, 100.0f, 100.0f, 0.0f, 30.0f }),
            make ("Forward", "Brighter and more upfront: an anti-aliased clipper takes half of the peaks.",
                  { 1.0f, 0.0f, 40.0f, 50.0f, 0.0f, 100.0f, 100.0f, 0.0f, 0.0f, 0.0f, 100.0f, 100.0f, 50.0f, 10.0f }),
            make ("Wide", "Keeps a wide mix wide: channels limit more independently while bass stays linked.",
                  { 1.5f, 0.0f, 60.0f, 50.0f, 10.0f, 100.0f, 100.0f, 0.0f, 0.0f, 0.0f, 50.0f, 60.0f, 0.0f, 30.0f }),
            // Appended (2026-12-06): earlier styles keep their place and sound.
            make ("Rounded", "For drum-led mixes: a soft anti-aliased clipper rounds off the hits so the gain barely moves (sustained peaks get rounded too).",
                  { 1.5f, 0.0f, 50.0f, 50.0f, 0.0f, 100.0f, 100.0f, 0.0f, 0.0f, 0.0f, 100.0f, 100.0f, 75.0f, 60.0f }),
        };
        return list;
    }

    void applyStyle (const Style& style, juce::AudioProcessorValueTreeState& state)
    {
        for (const auto& [id, value] : style.values)
            if (auto* parameter = state.getParameter (id))
            {
                parameter->beginChangeGesture();
                parameter->setValueNotifyingHost (parameter->convertTo0to1 (value));
                parameter->endChangeGesture();
            }
    }

    juce::String matchingStyle (juce::AudioProcessorValueTreeState& state)
    {
        for (const auto& style : styles())
        {
            bool matches = true;
            for (const auto& [id, value] : style.values)
            {
                auto* parameter = state.getParameter (id);
                const float now = parameter->convertFrom0to1 (parameter->getValue());
                const float wanted = parameter->convertFrom0to1 (parameter->convertTo0to1 (value)); // as snapped
                if (std::abs (now - wanted) > 1.0e-3f * juce::jmax (1.0f, std::abs (wanted)))
                {
                    matches = false;
                    break;
                }
            }
            if (matches)
                return style.name;
        }
        return {};
    }
} // namespace keel
