# Writes Keel's published measurement report (Markdown). CI runs it on every build.
add_executable(keel_measure main.cpp)
target_link_libraries(keel_measure PRIVATE keel_engine)
target_include_directories(keel_measure PRIVATE ${PROJECT_SOURCE_DIR}/tests)
