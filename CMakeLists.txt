cmake_minimum_required(VERSION 3.22)

# Universal binary (Apple Silicon + Intel) for macOS
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "")
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")

project(SpatialDelay3D VERSION 1.0.0)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()
if(MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

include(FetchContent)
FetchContent_Declare(JUCE
  GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
  GIT_TAG 8.0.4
  GIT_SHALLOW ON)
FetchContent_MakeAvailable(JUCE)

# On macOS the plug-in is copied into ~/Library/Audio/Plug-Ins after building.
# On Windows that folder needs admin rights, so copy the .vst3 by hand there.
if(APPLE)
  set(COPY_AFTER_BUILD TRUE)
  set(PLUGIN_FORMATS VST3 AU Standalone)
else()
  set(COPY_AFTER_BUILD FALSE)
  set(PLUGIN_FORMATS VST3 Standalone)
endif()

juce_add_plugin(SpatialDelay3D
  COMPANY_NAME "3D Delay"
  PRODUCT_NAME "3D Delay"
  PLUGIN_MANUFACTURER_CODE Tdly
  PLUGIN_CODE S3dl
  FORMATS ${PLUGIN_FORMATS}
  IS_SYNTH FALSE
  NEEDS_MIDI_INPUT FALSE
  NEEDS_MIDI_OUTPUT FALSE
  IS_MIDI_EFFECT FALSE
  EDITOR_WANTS_KEYBOARD_FOCUS FALSE
  VST3_CATEGORIES Fx Delay Spatial
  AU_MAIN_TYPE kAudioUnitType_Effect
  MICROPHONE_PERMISSION_ENABLED TRUE
  MICROPHONE_PERMISSION_TEXT "The standalone app uses audio input to test the effect."
  COPY_PLUGIN_AFTER_BUILD ${COPY_AFTER_BUILD})

target_sources(SpatialDelay3D PRIVATE
  Source/PluginProcessor.cpp
  Source/PluginEditor.cpp)

target_compile_definitions(SpatialDelay3D PUBLIC
  JUCE_WEB_BROWSER=0
  JUCE_USE_CURL=0
  JUCE_VST3_CAN_REPLACE_VST2=0
  JUCE_DISPLAY_SPLASH_SCREEN=0)

target_link_libraries(SpatialDelay3D
  PRIVATE
    juce::juce_audio_utils
  PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags)
