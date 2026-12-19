// Replacement global allocation functions that count allocations on threads that ask
// for it, so tests can prove the audio path never allocates.

#include "AllocationCounter.h"

#include <cstdlib>
#include <new>

#if defined(__SANITIZE_THREAD__)
    #define KEEL_TSAN 1
#elif defined(__has_feature)
    #if __has_feature(thread_sanitizer)
        #define KEEL_TSAN 1
    #endif
#endif

#if ! defined(KEEL_TSAN)
namespace
{
    thread_local bool counting = false;
    thread_local std::size_t allocations = 0;

    void* allocate (std::size_t size)
    {
        if (counting)
            ++allocations;

        if (void* p = std::malloc (size == 0 ? 1 : size))
            return p;

        throw std::bad_alloc();
    }
}

void* operator new (std::size_t size) { return allocate (size); }
void* operator new[] (std::size_t size) { return allocate (size); }
void operator delete (void* p) noexcept { std::free (p); }
void operator delete[] (void* p) noexcept { std::free (p); }
void operator delete (void* p, std::size_t) noexcept { std::free (p); }
void operator delete[] (void* p, std::size_t) noexcept { std::free (p); }
#else
namespace
{
    thread_local bool counting = false;
    thread_local std::size_t allocations = 0;
}
#endif

namespace keel::test
{

AllocationCounter::AllocationCounter()
{
    allocations = 0;
    counting = true;
}

AllocationCounter::~AllocationCounter() { counting = false; }

std::size_t AllocationCounter::count() const { return allocations; }

} // namespace keel::test
