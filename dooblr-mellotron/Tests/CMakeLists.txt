# Console tests that exercise the real plugin processor, DSP and editor.
add_executable(DooblrMellotronTests MellotronTests.cpp)

target_include_directories(DooblrMellotronTests
    PRIVATE
        "${PROJECT_SOURCE_DIR}/Source"
        $<TARGET_PROPERTY:DooblrMellotron,INCLUDE_DIRECTORIES>)

target_compile_definitions(DooblrMellotronTests
    PRIVATE
        $<TARGET_PROPERTY:DooblrMellotron,COMPILE_DEFINITIONS>
        DOOBLRMELLOTRON_PROJECT_VERSION="${PROJECT_VERSION}")

target_link_libraries(DooblrMellotronTests
    PRIVATE
        DooblrMellotron
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)

add_test(NAME DooblrMellotronTests COMMAND DooblrMellotronTests)
