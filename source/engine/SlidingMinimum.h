#pragma once

#include <cstddef>
#include <vector>

namespace keel
{

/** Exact minimum of the last `window` values pushed, in amortised O(1) per value.

    A monotonic deque (values kept in increasing order, oldest first) held in a
    fixed ring buffer, so nothing is allocated after prepare(). The window may be
    changed between pushes, up to the capacity given to prepare(). Shrinking it
    drops old values at once; growing it can't bring them back, so a longer window
    fills in one value per push. The minimum always covers at least the shorter of
    the old and new windows.
*/
class SlidingMinimum
{
public:
    void prepare (std::size_t maxWindow)
    {
        capacity = maxWindow + 1;
        values.assign (capacity, 1.0f);
        indices.assign (capacity, 0);
        reset();
    }

    void reset() noexcept
    {
        head = 0;
        size = 0;
        counter = 0;
    }

    /** Adds a value and returns the minimum of the last `window` values (window >= 1). */
    float push (float value, std::size_t window) noexcept
    {
        // Drop values at the back that the new one makes irrelevant.
        while (size > 0 && values[slot (size - 1)] >= value)
            --size;

        // The window can shrink between calls, so more than one may have expired.
        while (size > 0 && counter - indices[head] >= window)
        {
            head = (head + 1) % capacity;
            --size;
        }

        values[slot (size)] = value;
        indices[slot (size)] = counter;
        ++size;
        ++counter;

        return values[head];
    }

private:
    std::size_t slot (std::size_t offset) const noexcept { return (head + offset) % capacity; }

    std::vector<float> values;
    std::vector<std::size_t> indices;
    std::size_t capacity = 1, head = 0, size = 0, counter = 0;
};

} // namespace keel
