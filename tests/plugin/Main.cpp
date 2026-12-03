#include <juce_events/juce_events.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <catch2/catch_session.hpp>

#include <atomic>
#include <cstdlib>
#include <iostream>

namespace
{
    /** JUCE's assertions reach the logger in a Debug build (JUCE_LOG_ASSERTIONS, set in the
        top-level CMakeLists.txt) and are only printed; here any of them fails the run. */
    class AssertionLog final : public juce::Logger
    {
    public:
        void logMessage (const juce::String& message) override
        {
            std::cerr << message << std::endl;

            if (message.startsWith ("JUCE Assertion failure"))
                unexpected.fetch_add (1);
        }

        std::atomic<int> unexpected { 0 };
    };
}

int main (int argc, char* argv[])
{
    // Never deleted: the leak detector reports once main has returned.
    static auto* const log = new AssertionLog();
    juce::Logger::setCurrentLogger (log);

    auto result = 0;

    {
        juce::ScopedJuceInitialiser_GUI juce;
        result = Catch::Session().run (argc, argv);
    }

    if (const auto count = log->unexpected.load(); count > 0)
    {
        std::cerr << count << " unexpected JUCE assertion(s) (see above)" << std::endl;

        if (result == 0)
            result = EXIT_FAILURE;
    }

    return result;
}
