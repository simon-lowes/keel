#include "SettingsHistory.h"

#include "Parameters.h"
#include "PresetStore.h"

#include <algorithm>
#include <cmath>

namespace keel
{
    namespace
    {
        const juce::Identifier otherSet { "OtherSet" }, activeSetProperty { "active" };

        bool onMessageThread()
        {
            return juce::MessageManager::existsAndIsCurrentThread();
        }
    }

    bool SettingsHistory::covers (const juce::String& id)
    {
        for (const char* monitoring : { ids::listen, ids::preview, ids::previewTarget, ids::deliveryCheck,
                                        ids::deliveryTarget, ids::deliveryTolerance, ids::deliveryPeak, ids::codecPreview })
            if (id == monitoring)
                return false;
        return true;
    }

    SettingsHistory::SettingsHistory (juce::AudioProcessor& p) : processor (p)
    {
        for (auto* parameter : processor.getParameters())
        {
            auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (parameter);
            const auto index = static_cast<int> (covered.size());
            covered.push_back (ranged != nullptr && covers (ranged->getParameterID()) ? ranged : nullptr);
            if (covered.back() == nullptr)
                continue;
            if (ranged->getParameterID() == ids::aim)
                aimIndex = index;
            if (ranged->getParameterID() == ids::input)
                inputIndex = index;
            parameter->addListener (this);
        }
    }

    SettingsHistory::~SettingsHistory()
    {
        for (auto* parameter : covered)
            if (parameter != nullptr)
                parameter->removeListener (this);
    }

    //==============================================================================
    void SettingsHistory::parameterGestureChanged (int index, bool starting)
    {
        // A host may send gestures from elsewhere: only a person at a control counts.
        if (! onMessageThread() || muted > 0)
            return;

        if (starting)
        {
            begin();
            touch (index);
            // Aim moves Input from here on: undoing the switch puts Input back too.
            if (index == aimIndex)
                touch (inputIndex);
        }
        else
            end();
    }

    void SettingsHistory::touch (int index)
    {
        for (const auto& change : pending)
            if (change.index == index)
                return;
        const float now = covered[static_cast<std::size_t> (index)]->getValue();
        pending.push_back ({ index, now, now });
    }

    void SettingsHistory::begin()
    {
        ++depth;
    }

    void SettingsHistory::end()
    {
        if (depth > 0 && --depth == 0)
            commit();
    }

    void SettingsHistory::commit()
    {
        Step step;
        step.swap (pending);
        bool changed = false;
        for (auto& change : step)
        {
            change.after = covered[static_cast<std::size_t> (change.index)]->getValue();
            changed = changed || ! juce::exactlyEqual (change.before, change.after);
        }
        if (! changed)
            return;
        std::erase_if (step, [this] (const Change& c) { return c.index != inputIndex && juce::exactlyEqual (c.before, c.after); });

        const auto now = juce::Time::getMillisecondCounter();
        const juce::ScopedLock held (lock);
        auto& steps = history[static_cast<std::size_t> (active.load())];
        const bool knob = step.size() == 1 && ! covered[static_cast<std::size_t> (step[0].index)]->isDiscrete();
        if (knob && steps.redo.empty() && ! steps.undo.empty() && now - lastCommit < mergeMilliseconds
            && steps.undo.back().size() == 1 && steps.undo.back()[0].index == step[0].index)
        {
            steps.undo.back()[0].after = step[0].after;
        }
        else
        {
            steps.redo.clear();
            steps.undo.push_back (std::move (step));
            if (steps.undo.size() > static_cast<std::size_t> (maxSteps))
                steps.undo.erase (steps.undo.begin());
        }
        lastCommit = now;
    }

    //==============================================================================
    bool SettingsHistory::canUndo() const
    {
        const juce::ScopedLock held (lock);
        return ! history[static_cast<std::size_t> (active.load())].undo.empty();
    }

    bool SettingsHistory::canRedo() const
    {
        const juce::ScopedLock held (lock);
        return ! history[static_cast<std::size_t> (active.load())].redo.empty();
    }

    void SettingsHistory::step (bool backwards)
    {
        std::vector<std::pair<int, float>> values;
        {
            const juce::ScopedLock held (lock);
            auto& steps = history[static_cast<std::size_t> (active.load())];
            auto& from = backwards ? steps.undo : steps.redo;
            auto& to = backwards ? steps.redo : steps.undo;
            if (from.empty() || depth > 0)
                return;
            to.push_back (std::move (from.back()));
            from.pop_back();
            for (const auto& change : to.back())
                values.emplace_back (change.index, backwards ? change.before : change.after);
            lastCommit = juce::Time::getMillisecondCounter() - mergeMilliseconds; // the next turn is its own step
        }
        apply (values);
    }

    void SettingsHistory::chooseSet (int set)
    {
        set = juce::jlimit (0, 1, set);
        if (set == active.load() || depth > 0)
            return;

        std::vector<std::pair<int, float>> values;
        auto playing = current();
        {
            const juce::ScopedLock held (lock);
            if (other.empty())
                other = playing;
            std::swap (other, playing);
            active = set;
            for (std::size_t i = 0; i < covered.size(); ++i)
                if (covered[i] != nullptr)
                    values.emplace_back (static_cast<int> (i), playing[i]);
        }
        apply (values);
    }

    void SettingsHistory::copyToOther()
    {
        auto playing = current();
        const juce::ScopedLock held (lock);
        other = std::move (playing);
        // Its undo steps started from settings that are gone.
        history[static_cast<std::size_t> (1 - active.load())] = {};
    }

    std::vector<float> SettingsHistory::current() const
    {
        std::vector<float> values (covered.size(), 0.0f);
        for (std::size_t i = 0; i < covered.size(); ++i)
            if (covered[i] != nullptr)
                values[i] = covered[i]->getValue();
        return values;
    }

    void SettingsHistory::apply (const std::vector<std::pair<int, float>>& values)
    {
        const Unrecorded quiet (*this);
        for (const auto& [index, value] : values)
        {
            auto* parameter = covered[static_cast<std::size_t> (index)];
            if (juce::exactlyEqual (parameter->getValue(), value))
                continue;
            parameter->beginChangeGesture();
            parameter->setValueNotifyingHost (value);
            parameter->endChangeGesture();
        }
    }

    //==============================================================================
    void SettingsHistory::save (juce::ValueTree& state) const
    {
        state.removeChild (state.getChildWithName (otherSet), nullptr);

        const juce::ScopedLock held (lock);
        if (other.empty())
            return;
        // By ID and in real units, as the parameters themselves are saved.
        juce::ValueTree child (otherSet);
        child.setProperty (activeSetProperty, active.load() == 0 ? "A" : "B", nullptr);
        write (child, other);
        state.appendChild (child, nullptr);
    }

    void SettingsHistory::load (juce::ValueTree& state)
    {
        const auto child = state.getChildWithName (otherSet);
        state.removeChild (child, nullptr);

        const juce::ScopedLock held (lock);
        history = {};
        other.clear();
        active = 0;
        if (! child.isValid())
            return;

        active = child.getProperty (activeSetProperty).toString() == "B" ? 1 : 0;
        other = read (child);
    }

    //==============================================================================
    void SettingsHistory::write (juce::ValueTree& tree, const std::vector<float>& values) const
    {
        for (std::size_t i = 0; i < covered.size(); ++i)
            if (covered[i] != nullptr)
            {
                juce::ValueTree value ("VALUE");
                value.setProperty ("id", covered[i]->getParameterID(), nullptr);
                value.setProperty ("value", covered[i]->convertFrom0to1 (values[i]), nullptr);
                tree.appendChild (value, nullptr);
            }
    }

    std::vector<float> SettingsHistory::read (const juce::ValueTree& tree) const
    {
        std::vector<float> values (covered.size(), 0.0f);
        for (std::size_t i = 0; i < covered.size(); ++i)
        {
            if (covered[i] == nullptr)
                continue;
            // Missing (saved before the parameter existed) or not a number: its default.
            values[i] = covered[i]->getDefaultValue();
            const auto saved = tree.getChildWithProperty ("id", covered[i]->getParameterID());
            const auto text = saved.getProperty ("value").toString();
            const auto real = static_cast<float> (text.getDoubleValue());
            if (text.isNotEmpty() && text.containsOnly ("0123456789.eE+-") && std::isfinite (real))
                values[i] = covered[i]->convertTo0to1 (real);
        }
        return values;
    }

    std::unique_ptr<juce::XmlElement> SettingsHistory::toPreset() const
    {
        juce::ValueTree preset (PresetStore::tag);
        preset.setProperty ("version", 1, nullptr);
        write (preset, current());
        return preset.createXml();
    }

    void SettingsHistory::applyPreset (const juce::XmlElement& xml)
    {
        const auto values = read (juce::ValueTree::fromXml (xml));
        const Group oneStep (*this);
        for (std::size_t i = 0; i < covered.size(); ++i)
        {
            auto* parameter = covered[i];
            if (parameter == nullptr || juce::exactlyEqual (parameter->getValue(), values[i]))
                continue;
            parameter->beginChangeGesture();
            parameter->setValueNotifyingHost (values[i]);
            parameter->endChangeGesture();
        }
    }
} // namespace keel
