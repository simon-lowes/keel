#include "SlidingMinimum.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <random>
#include <vector>

TEST_CASE ("SlidingMinimum matches a brute-force minimum", "[engine]")
{
    std::mt19937 random (1234);
    std::uniform_real_distribution<float> value (0.0f, 1.0f);
    std::uniform_int_distribution<std::size_t> windows (1, 64);

    keel::SlidingMinimum minimum;
    minimum.prepare (64);

    std::vector<float> history;
    std::size_t effective = 0; // values it still holds: a longer window can't bring back ones already dropped

    for (int i = 0; i < 20000; ++i)
    {
        const float v = value (random);
        // The window changes now and then, as hold does.
        const std::size_t window = (i % 500 < 250) ? 17 : windows (random);
        history.push_back (v);

        const float got = minimum.push (v, window);

        effective = std::min (window, effective + 1);
        const auto from = history.end() - static_cast<long> (effective);
        const float expected = *std::min_element (from, history.end());

        REQUIRE (got == expected);
    }
}
