cmake_minimum_required(VERSION 3.22)

# Must be set before project(). Ignored on other platforms.
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS version")

project(MIC_MATCHER VERSION 1.0.0)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# JUCE: use a local checkout in external/JUCE if there is one, otherwise download it.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/external/JUCE/CMakeLists.txt")
    add_subdirectory(external/JUCE)
else()
    include(FetchContent)
    FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 9.0.7 GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(JUCE)
endif()

#==============================================================================
# Plugin: VST3 + Standalone everywhere, plus Audio Unit on macOS
set(MICMATCHER_FORMATS VST3 Standalone)
if(APPLE)
    list(APPEND MICMATCHER_FORMATS AU)
endif()

juce_add_plugin(MicMatcher
    COMPANY_NAME "MicMatcher"
    PLUGIN_MANUFACTURER_CODE Mmat
    PLUGIN_CODE Mmc1
    FORMATS ${MICMATCHER_FORMATS}
    PRODUCT_NAME "Mic Matcher"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES Fx EQ
    AU_MAIN_TYPE kAudioUnitType_Effect)

target_sources(MicMatcher PRIVATE
    Source/MatchEngine.cpp
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp)

target_compile_definitions(MicMatcher PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    # Standalone on Linux: JACK / PipeWire besides ALSA (libjack is loaded at runtime if present)
    $<$<PLATFORM_ID:Linux>:JUCE_JACK=1>)

target_link_libraries(MicMatcher
    PRIVATE
        juce::juce_audio_utils
        juce::juce_audio_formats
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

#==============================================================================
# Test harness: runs the analysis engine and hosts the built VST3 like a DAW
option(MICMATCHER_BUILD_TESTS "Build the command line test harness" ON)
if(MICMATCHER_BUILD_TESTS)
    juce_add_console_app(MicMatcherTest PRODUCT_NAME "MicMatcherTest")
    target_sources(MicMatcherTest PRIVATE Tests/MicMatcherTest.cpp Source/MatchEngine.cpp)
    target_compile_definitions(MicMatcherTest PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_PLUGINHOST_VST3=1
        JUCE_USE_WINRT_MIDI=0)
    target_link_libraries(MicMatcherTest
        PRIVATE
            juce::juce_audio_processors
            juce::juce_audio_formats
            juce::juce_dsp
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)

    # Synthetic end-to-end test (no recordings needed): analysis accuracy, filter design,
    # and the built VST3 hosted like a DAW would. Run with: ctest --test-dir build -C Release
    enable_testing()
    add_test(NAME selftest
             COMMAND MicMatcherTest selftest "$<GENEX_EVAL:$<TARGET_PROPERTY:MicMatcher_VST3,JUCE_PLUGIN_ARTEFACT_FILE>>")
endif()
