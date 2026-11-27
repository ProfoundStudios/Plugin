cmake_minimum_required(VERSION 3.22)

# Windows: link the C++ runtime statically, so the plugin loads on machines
# without the Visual C++ Redistributable installed (a DAW silently skips a
# plugin whose DLL dependencies are missing).
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

project(HumTune VERSION 0.1.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(APPLE)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "10.13" CACHE STRING "")
    set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "")
endif()

# JUCE: pass -DJUCE_DIR=/path/to/JUCE, or let CMake download it.
set(JUCE_DIR "" CACHE PATH "Path to a JUCE checkout")
if(JUCE_DIR)
    add_subdirectory(${JUCE_DIR} JUCE)
else()
    include(FetchContent)
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 8.0.4
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(JUCE)
endif()

# ---- DSP library (no JUCE) -------------------------------------------------
add_library(HumTuneDsp STATIC
    Source/dsp/Yin.cpp
    Source/dsp/HumAnalyzer.cpp
    Source/dsp/OfflineTuner.cpp)
target_include_directories(HumTuneDsp PUBLIC Source/dsp)
set_target_properties(HumTuneDsp PROPERTIES POSITION_INDEPENDENT_CODE ON)

# ---- Plugin ------------------------------------------------------------------
juce_add_plugin(HumTune
    COMPANY_NAME "FL Tools"
    BUNDLE_ID "com.fltools.humtune"
    PLUGIN_MANUFACTURER_CODE Fltl
    PLUGIN_CODE HmTn
    FORMATS VST3 Standalone
    PRODUCT_NAME "HumTune"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES Fx Pitch\ Shift)

target_sources(HumTune PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp)

target_compile_definitions(HumTune PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_USE_MP3AUDIOFORMAT=1
    JUCE_MODAL_LOOPS_PERMITTED=1
    JUCE_DISPLAY_SPLASH_SCREEN=0)

target_link_libraries(HumTune
    PRIVATE
        HumTuneDsp
        juce::juce_audio_utils
        juce::juce_audio_formats
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

# ---- Tests -------------------------------------------------------------------
enable_testing()
add_executable(HumTuneDspTests tests/dsp_tests.cpp)
target_link_libraries(HumTuneDspTests PRIVATE HumTuneDsp)
add_test(NAME dsp COMMAND HumTuneDspTests)

# Loads the built VST3 in a minimal JUCE host and runs the full workflow.
option(HUMTUNE_HOST_TEST "Build the VST3 host test" ON)
if(HUMTUNE_HOST_TEST)
    juce_add_console_app(HumTuneHostTest PRODUCT_NAME "HumTuneHostTest")
    target_sources(HumTuneHostTest PRIVATE tests/host_test.cpp)
    target_compile_definitions(HumTuneHostTest PRIVATE
        JUCE_PLUGINHOST_VST3=1 JUCE_MODAL_LOOPS_PERMITTED=1 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(HumTuneHostTest PRIVATE
        HumTuneDsp juce::juce_audio_processors juce::juce_gui_basics
        juce::juce_recommended_config_flags)
    add_dependencies(HumTuneHostTest HumTune_VST3)
endif()

# Drives the processor and editor in-process (capture -> analyse -> playback -> export).
if(HUMTUNE_HOST_TEST)
    juce_add_console_app(HumTuneWorkflowTest PRODUCT_NAME "HumTuneWorkflowTest")
    target_sources(HumTuneWorkflowTest PRIVATE tests/workflow_test.cpp)
    # Reuse the plugin's compiled JUCE code: same include paths and defines, no second copy.
    target_include_directories(HumTuneWorkflowTest PRIVATE $<TARGET_PROPERTY:HumTune,INCLUDE_DIRECTORIES>)
    target_compile_definitions(HumTuneWorkflowTest PRIVATE $<TARGET_PROPERTY:HumTune,COMPILE_DEFINITIONS>)
    target_link_libraries(HumTuneWorkflowTest PRIVATE HumTune)
endif()
