add_executable(keel_tests
    AllocationCounter.cpp
    SlidingMinimumTests.cpp
    PeakLimiterTests.cpp
    OversamplerTests.cpp
    TruePeakTests.cpp
    LimiterChainTests.cpp
    LoudnessMeterTests.cpp
    LowEndTests.cpp
    DetectionTests.cpp
    ClipperTests.cpp
    CodecPreviewTests.cpp
    MacrosTests.cpp
    ListenStageTests.cpp
    DitherTests.cpp
    QualityMeasuresTests.cpp
    FinePeaksTests.cpp
    DeliverySpecTests.cpp
    DcFilterTests.cpp
    DistortionMeterTests.cpp
    LookaheadTests.cpp
    ExternalKeyTests.cpp
    LoudnessAimTests.cpp
    SteadyLinkTests.cpp)

target_link_libraries(keel_tests PRIVATE keel_engine keel_codec Catch2::Catch2WithMain)
target_include_directories(keel_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

include(CTest)
list(APPEND CMAKE_MODULE_PATH ${catch2_SOURCE_DIR}/extras)
include(Catch)
catch_discover_tests(keel_tests ADD_TAGS_AS_LABELS)

# The long stress runs (hidden tags, left out above) get their own entries.
add_test(NAME "Stress: ceiling never crossed" COMMAND keel_tests "[stress]")
set_tests_properties("Stress: ceiling never crossed" PROPERTIES LABELS stress)
add_test(NAME "Stress: true peak never crossed" COMMAND keel_tests "[tpstress]")
set_tests_properties("Stress: true peak never crossed" PROPERTIES LABELS stress)

# The plug-in itself, when it's built.
if(KEEL_BUILD_PLUGIN)
    add_subdirectory(plugin)
endif()
