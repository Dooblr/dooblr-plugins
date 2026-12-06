# Console tests that exercise the real plugin processor, DSP and editor.
add_executable(DooblrSidechainTests SidechainTests.cpp)

target_include_directories(DooblrSidechainTests
    PRIVATE
        "${PROJECT_SOURCE_DIR}/Source"
        $<TARGET_PROPERTY:DooblrSidechain,INCLUDE_DIRECTORIES>)

target_compile_definitions(DooblrSidechainTests
    PRIVATE
        $<TARGET_PROPERTY:DooblrSidechain,COMPILE_DEFINITIONS>
        DOOBLRSIDECHAIN_PROJECT_VERSION="${PROJECT_VERSION}")

target_link_libraries(DooblrSidechainTests
    PRIVATE
        DooblrSidechain
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)

add_test(NAME DooblrSidechainTests COMMAND DooblrSidechainTests)
