cmake_minimum_required(VERSION 3.25)

# Both must be set before project(): it creates the deployment target's cache entry.
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS version")
# The Visual C++ runtime linked in, so the plug-ins load on PCs without the redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>" CACHE STRING "MSVC runtime")

project(Keel VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# 32-bit x86 builds (Windows Win32, Linux i686) are for older hosts and bridges.
# MSVC targets SSE2 there already; GCC and Clang default to x87 maths, which is
# slower and rounds differently.
if(CMAKE_SIZEOF_VOID_P EQUAL 4 AND NOT MSVC AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(i.86|x86|x86_64|AMD64)$")
    add_compile_options(-msse2 -mfpmath=sse)
endif()

option(KEEL_BUILD_TESTS "Build the unit tests" ON)
option(KEEL_BUILD_PLUGIN "Build the plug-in (needs JUCE); OFF builds and tests the engine alone" ON)
option(KEEL_BUILD_CLAP "Build the CLAP format" ON)

# AAX (Pro Tools). JUCE bundles Avid's AAX SDK, which is licensed either under GPL v3
# (never acceptable here) or under Avid's free AAX SDK licence agreement. Leave this
# off until that agreement is signed; see docs/aax.md.
option(KEEL_BUILD_AAX "Build the AAX format (needs the signed Avid AAX SDK licence)" OFF)
set(KEEL_AAX_SDK "" CACHE PATH "A downloaded AAX SDK folder to use instead of the copy bundled with JUCE")

# Sanitizer builds, e.g. -DKEEL_SANITIZE=address,undefined or realtime (Clang 20+).
set(KEEL_SANITIZE "" CACHE STRING "Sanitizers to build with, as -fsanitize takes them")
if(KEEL_SANITIZE)
    add_compile_options(-fsanitize=${KEEL_SANITIZE} -fno-omit-frame-pointer)
    add_link_options(-fsanitize=${KEEL_SANITIZE})

    # KEEL_NONBLOCKING also asks Clang to check at compile time that everything called
    # is marked too, which JUCE and the standard library are not; the sanitizer checks
    # what actually runs instead.
    if(KEEL_SANITIZE MATCHES "realtime")
        add_compile_options(-Wno-function-effects)
    endif()
endif()

# Debug builds report JUCE's assertions through juce::Logger, so the plug-in tests can
# fail on one they didn't expect (tests/plugin/Main.cpp).
add_compile_definitions($<$<CONFIG:Debug>:JUCE_LOG_ASSERTIONS=1>)

include(cmake/Dependencies.cmake)

add_subdirectory(source/engine)
add_subdirectory(tools/measure)

if(KEEL_BUILD_PLUGIN OR KEEL_BUILD_TESTS)
    add_subdirectory(source/codec)
endif()

if(KEEL_BUILD_PLUGIN)
    add_subdirectory(source/plugin)
endif()

if(KEEL_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
