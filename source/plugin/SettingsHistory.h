#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <atomic>
#include <vector>

namespace keel
{
    /** Undo, redo and two sets of settings, A and B.

        - Undo steps come from gestures: what a person does with a control, here or in
          the host's own view. Automation played back makes none, nor does Aim moving
          Input, and undoing puts back only what the gesture touched.
        - Several gestures inside a Group (a style) are one step. So are quick turns of
          one knob (a mouse wheel sends a gesture per notch).
        - A and B each hold every setting that shapes the master, with its own undo
          history. What you listen to and the Delivery Check stay put. B starts as a
          copy of A the first time it's chosen.
        - Only the set not playing needs saving, and only once B has been used, so a
          session that never touches it is written exactly as before.

        Owned by the processor, so it outlives the interface. Everything here belongs to
        the message thread, bar the state calls, which a host may make from another;
        nothing is ever called on, or waits for, the audio thread.
    */
    class SettingsHistory final : private juce::AudioProcessorParameter::Listener
    {
    public:
        explicit SettingsHistory (juce::AudioProcessor&);
        ~SettingsHistory() override;

        bool canUndo() const;
        bool canRedo() const;
        void undo() { step (true); }
        void redo() { step (false); }

        /** 0 is A, 1 is B. */
        int activeSet() const noexcept { return active.load(); }
        void chooseSet (int);

        /** Makes the set not playing a copy of the one that is. */
        void copyToOther();

        /** Everything changed while one of these exists is a single undo step. */
        class Group
        {
        public:
            explicit Group (SettingsHistory& h) : history (h) { history.begin(); }
            ~Group() { history.end(); }

        private:
            SettingsHistory& history;
            JUCE_DECLARE_NON_COPYABLE (Group)
        };

        /** Changes made while one of these exists leave no undo step (Aim). */
        class Unrecorded
        {
        public:
            explicit Unrecorded (SettingsHistory& h) : history (h) { ++history.muted; }
            ~Unrecorded() { --history.muted; }

        private:
            SettingsHistory& history;
            JUCE_DECLARE_NON_COPYABLE (Unrecorded)
        };

        /** Adds the set not playing to a state about to be saved, if B has been used. */
        void save (juce::ValueTree& state) const;

        /** Takes the other set out of a loaded state (absent: B is unused) and forgets
            every undo step: they belong to the session before. */
        void load (juce::ValueTree& state);

        /** The settings playing now, as a preset: by parameter ID, in real units. */
        std::unique_ptr<juce::XmlElement> toPreset() const;

        /** Plays a preset as one undo step. Settings it lacks (saved before they existed)
            or that aren't numbers go to their defaults, as in an old session. */
        void applyPreset (const juce::XmlElement&);

        /** Whether A/B, undo and presets cover a parameter: all but listening and the Delivery Check. */
        static bool covers (const juce::String& parameterId);

        static constexpr int maxSteps = 200;
        static constexpr juce::uint32 mergeMilliseconds = 500;

    private:
        struct Change
        {
            int index;           // of the parameter
            float before, after; // 0 to 1
        };
        using Step = std::vector<Change>;

        struct Steps
        {
            std::vector<Step> undo, redo;
        };

        void parameterValueChanged (int, float) override {}
        void parameterGestureChanged (int index, bool starting) override;
        void begin();
        void end();
        void touch (int index);
        void commit();
        void step (bool backwards);
        std::vector<float> current() const;
        void apply (const std::vector<std::pair<int, float>>& values);
        void write (juce::ValueTree&, const std::vector<float>&) const;
        std::vector<float> read (const juce::ValueTree&) const;

        juce::AudioProcessor& processor;
        std::vector<juce::RangedAudioParameter*> covered; // by parameter index; null where not covered
        int aimIndex = -1, inputIndex = -1;

        juce::CriticalSection lock; // never taken on the audio thread, nor held while the host is told of a change
        std::array<Steps, 2> history;
        std::vector<float> other; // the set not playing; empty until B is used
        std::atomic<int> active { 0 };

        // Message thread only.
        Step pending;
        int depth = 0, muted = 0;
        juce::uint32 lastCommit = 0;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SettingsHistory)
    };
} // namespace keel
