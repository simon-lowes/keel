#pragma once

#include <cstddef>

namespace keel::test
{

/** Counts global operator new calls made on this thread while alive. */
class AllocationCounter
{
public:
    AllocationCounter();
    ~AllocationCounter();

    std::size_t count() const;
};

} // namespace keel::test
