# Console tests that exercise the real plugin processor, DSP and editor.
add_executable(Dooblr303Tests Tests303.cpp)

target_include_directories(Dooblr303Tests
    PRIVATE
        "${PROJECT_SOURCE_DIR}/Source"
        $<TARGET_PROPERTY:Dooblr303,INCLUDE_DIRECTORIES>)

target_compile_definitions(Dooblr303Tests
    PRIVATE
        $<TARGET_PROPERTY:Dooblr303,COMPILE_DEFINITIONS>
        DOOBLR303_PROJECT_VERSION="${PROJECT_VERSION}")

target_link_libraries(Dooblr303Tests
    PRIVATE
        Dooblr303
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)

add_test(NAME Dooblr303Tests COMMAND Dooblr303Tests)
