# The DSP engine: no JUCE, no allocation, locks or I/O on the audio path.
add_library(keel_engine STATIC
    BandSplitter.cpp
    Clipper.cpp
    DcFilter.cpp
    DistortionMeter.cpp
    Dither.cpp
    LimiterChain.cpp
    ListenStage.cpp
    LoudnessAim.cpp
    LoudnessMeter.cpp
    Macros.cpp
    Oversampler.cpp
    PeakLimiter.cpp
    SlowStage.cpp
    TruePeakInterpolator.cpp
    TruePeakStage.cpp)

target_include_directories(keel_engine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(keel_engine PUBLIC cxx_std_20)
set_target_properties(keel_engine PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(MSVC)
    target_compile_options(keel_engine PRIVATE /W4)
else()
    target_compile_options(keel_engine PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion)
endif()
