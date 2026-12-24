set(KEEL_FORMATS VST3 Standalone)
if(APPLE)
    list(APPEND KEEL_FORMATS AU)
endif()

# Pro Tools is 64-bit only and runs on macOS and Windows only.
if(KEEL_BUILD_AAX)
    if((APPLE OR WIN32) AND CMAKE_SIZEOF_VOID_P EQUAL 8)
        if(KEEL_AAX_SDK)
            juce_set_aax_sdk_path("${KEEL_AAX_SDK}")
        endif()
        list(APPEND KEEL_FORMATS AAX)
    else()
        message(STATUS "AAX is built for 64-bit macOS and Windows only; skipping it here.")
    endif()
endif()

# CI numbers each run (GITHUB_RUN_NUMBER) so beta drops of the same version can be
# told apart; a local build has no number.
set(KEEL_BUILD_NUMBER "$ENV{GITHUB_RUN_NUMBER}" CACHE STRING "Build number (CI run), empty for a local build")
if(NOT KEEL_BUILD_NUMBER MATCHES "^[0-9]*$")
    message(FATAL_ERROR "KEEL_BUILD_NUMBER must be a whole number, not ${KEEL_BUILD_NUMBER}")
endif()
set(KEEL_COMMIT "unknown")
find_package(Git QUIET)
if(GIT_FOUND)
    execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse --short=7 HEAD
                    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
                    OUTPUT_VARIABLE gitCommit OUTPUT_STRIP_TRAILING_WHITESPACE
                    RESULT_VARIABLE gitResult ERROR_QUIET)
    if(gitResult EQUAL 0 AND gitCommit MATCHES "^[0-9a-f]+$")
        set(KEEL_COMMIT "${gitCommit}")
    endif()
endif()
if(KEEL_BUILD_NUMBER)
    set(keelBundleVersion BUILD_VERSION "${KEEL_BUILD_NUMBER}")
endif()

juce_add_plugin(Keel
    PRODUCT_NAME "Keel"
    COMPANY_NAME "Keel"
    BUNDLE_ID "com.keel.keel"
    PLUGIN_MANUFACTURER_CODE Keel
    PLUGIN_CODE Kel1
    FORMATS ${KEEL_FORMATS}
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    # macOS gives the standalone app no audio input without a reason string;
    # plug-ins use their host's permission.
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "Keel processes your audio input through the limiter when run as a standalone app."
    VST3_CATEGORIES Fx Dynamics Mastering
    AU_MAIN_TYPE kAudioUnitType_Effect
    AAX_CATEGORY AAX_ePlugInCategory_Dynamics
    ${keelBundleVersion}
    COPY_PLUGIN_AFTER_BUILD FALSE)

# Only the editor's bottom-right build label needs these, so a new commit recompiles one file.
set_source_files_properties(PluginEditor.cpp PROPERTIES COMPILE_DEFINITIONS
    "KEEL_VERSION=\"${PROJECT_VERSION}\";KEEL_BUILD_NUMBER=\"${KEEL_BUILD_NUMBER}\";KEEL_COMMIT=\"${KEEL_COMMIT}\"")

target_sources(Keel PRIVATE
    EditorWindow.cpp
    LookAndFeel.cpp
    PluginEditor.cpp
    PluginProcessor.cpp
    PresetStore.cpp
    SettingsHistory.cpp
    Styles.cpp)

target_compile_definitions(Keel PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    # JUCE's own copies, for audio files Keel never reads: only cmake/CodecLibraries.cmake's ship.
    JUCE_USE_OGGVORBIS=0
    JUCE_USE_OPUS=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0)

target_link_libraries(Keel
    PRIVATE
        keel_codec
        keel_engine
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
    # The 32-bit standalone app gets 4 GB of address space on 64-bit Windows, not 2.
    # (A plug-in gets whatever its host was linked with.)
    target_link_options(Keel_Standalone PRIVATE /LARGEADDRESSAWARE)
endif()

if(KEEL_BUILD_CLAP)
    clap_juce_extensions_plugin(TARGET Keel
        CLAP_ID "com.keel.keel"
        CLAP_FEATURES audio-effect limiter mastering stereo)
endif()

# Every macOS bundle signed (ad hoc until there is a Developer ID). JUCE signs only the
# VST3, and before it writes the VST3's moduleinfo.json, which breaks that seal; the
# Audio Unit, CLAP and app it leaves unsigned. Signed again here, last, wherever the
# signature doesn't check out (.github/workflows/build.yml checks the installed bundles).
if(APPLE)
    foreach(format IN ITEMS VST3 AU CLAP Standalone)
        if(TARGET Keel_${format})
            add_custom_command(TARGET Keel_${format} POST_BUILD
                COMMAND sh -c "codesign --verify \"$0\" 2>/dev/null || codesign --force --sign - \"$0\"" "$<TARGET_BUNDLE_DIR:Keel_${format}>"
                VERBATIM)
        endif()
    endforeach()
endif()
