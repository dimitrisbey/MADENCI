cmake_minimum_required(VERSION 3.22)
project(MADENCI VERSION 0.7.0)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# VC++ redistributable gerekmesin
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

include(FetchContent)
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.6
    GIT_SHALLOW ON)
FetchContent_MakeAvailable(JUCE)

juce_add_plugin(MADENCI
    COMPANY_NAME "Madenci"
    PLUGIN_MANUFACTURER_CODE Mden
    PLUGIN_CODE Mdnc
    FORMATS VST3
    PRODUCT_NAME "MADENCI"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES Fx)

juce_add_binary_data(MadenciAssets SOURCES Assets/LEVIBRUSH.ttf)

target_sources(MADENCI PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp)

target_compile_definitions(MADENCI PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0)

if(MSVC)
    target_compile_options(MADENCI PRIVATE /utf-8)
endif()

target_link_libraries(MADENCI
    PRIVATE juce::juce_audio_utils juce::juce_opengl MadenciAssets
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags)
