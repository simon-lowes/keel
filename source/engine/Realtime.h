#pragma once

/*  Marks for Clang's RealtimeSanitizer (-fsanitize=realtime, Clang 20 and later; CI builds
    the tests with it, see .github/workflows/build.yml).

    KEEL_NONBLOCKING goes after a function's parameter list (and noexcept), before override:

        void process (...) noexcept KEEL_NONBLOCKING;

    In a RealtimeSanitizer build every call into such a function is checked as it runs:
    taking or freeing memory, a lock, or a system call that can block, anywhere beneath
    it, stops the program with the stack that did it. In every other build it is nothing,
    so compilers that don't know the attribute never see it. */

#if defined (__has_feature)
 #if __has_feature (realtime_sanitizer)
  #define KEEL_REALTIME_SANITIZER 1
 #endif
#endif

#if defined (KEEL_REALTIME_SANITIZER)
 #include <sanitizer/rtsan_interface.h>
 #define KEEL_NONBLOCKING [[clang::nonblocking]]
#else
 #define KEEL_NONBLOCKING
#endif

namespace keel
{

#if defined (KEEL_REALTIME_SANITIZER)
using ScopedRealtimeCheckOff = __rtsan::ScopedDisabler;
#else
struct ScopedRealtimeCheckOff
{
    ScopedRealtimeCheckOff() noexcept {}
    ScopedRealtimeCheckOff (const ScopedRealtimeCheckOff&) = delete;
    ScopedRealtimeCheckOff& operator= (const ScopedRealtimeCheckOff&) = delete;
};
#endif

} // namespace keel
