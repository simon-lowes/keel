add_executable(keel_tests
    AllocationCounter.cpp
    SlidingMinimumTests.cpp
    PeakLimiterTests.cpp)

target_link_libraries(keel_tests PRIVATE keel_engine Catch2::Catch2WithMain)
target_include_directories(keel_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

include(CTest)
list(APPEND CMAKE_MODULE_PATH ${catch2_SOURCE_DIR}/extras)
include(Catch)
catch_discover_tests(keel_tests ADD_TAGS_AS_LABELS)

# The long ceiling stress run ([.stress], left out above) gets its own entry.
add_test(NAME "Stress: ceiling never crossed" COMMAND keel_tests "[stress]")
set_tests_properties("Stress: ceiling never crossed" PROPERTIES LABELS stress)
