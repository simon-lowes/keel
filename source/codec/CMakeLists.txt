# The codec preview: JUCE-free like the engine, but not part of it, since it runs a thread
# and allocates there. Its audio-thread half does neither.
find_package(Threads REQUIRED)

add_library(keel_codec STATIC
    CodecPreview.cpp
    CodecStream.cpp
    Resampler.cpp)

target_include_directories(keel_codec PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(keel_codec PUBLIC keel_engine PRIVATE opus keel_vorbis Threads::Threads)
target_compile_features(keel_codec PUBLIC cxx_std_20)
set_target_properties(keel_codec PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(MSVC)
    target_compile_options(keel_codec PRIVATE /W4)
else()
    target_compile_options(keel_codec PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion)
endif()
