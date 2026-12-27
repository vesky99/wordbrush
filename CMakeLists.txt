cmake_minimum_required(VERSION 3.22)
project(WordBrush VERSION 0.1.0)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

include(FetchContent)
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.4
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(JUCE)

juce_add_plugin(WordBrush
    PRODUCT_NAME "WordBrush"
    PLUGIN_MANUFACTURER_CODE Home
    PLUGIN_CODE Wbr1
    FORMATS VST3)

target_sources(WordBrush PRIVATE Main.cpp)
target_compile_definitions(WordBrush PUBLIC
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(WordBrush PRIVATE juce::juce_audio_utils)
