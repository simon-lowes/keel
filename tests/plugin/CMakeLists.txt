# Tests that load the whole plug-in: parameters, state, listening and the interface,
# as a host drives them.
add_executable(keel_plugin_tests
    EditorWindowTests.cpp
    Main.cpp
    PluginTests.cpp
    PresetTests.cpp
    SettingsHistoryTests.cpp)

target_link_libraries(keel_plugin_tests PRIVATE Keel Catch2::Catch2)
target_include_directories(keel_plugin_tests PRIVATE
    $<TARGET_PROPERTY:Keel,INCLUDE_DIRECTORIES>
    ${PROJECT_SOURCE_DIR}/source/plugin
    ${PROJECT_SOURCE_DIR}/tests)
target_compile_definitions(keel_plugin_tests PRIVATE
    $<TARGET_PROPERTY:Keel,COMPILE_DEFINITIONS>)

# A hang fails in two minutes, not CTest's 25.
catch_discover_tests(keel_plugin_tests ADD_TAGS_AS_LABELS PROPERTIES TIMEOUT 120)

