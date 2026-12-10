cmake_minimum_required(VERSION 3.22)
project(ReverseStutter VERSION 0.1.0)
set(CMAKE_CXX_STANDARD 17)

include(FetchContent)
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.10)
FetchContent_MakeAvailable(JUCE)

juce_add_plugin(ReverseStutter
    PRODUCT_NAME "Reverse Stutter"
    COMPANY_NAME "Benim Studyom"
    PLUGIN_MANUFACTURER_CODE Bstd
    PLUGIN_CODE Rvst
    FORMATS AU VST3 Standalone
    MICROPHONE_PERMISSION_ENABLED TRUE
    COPY_PLUGIN_AFTER_BUILD TRUE)

target_sources(ReverseStutter PRIVATE Plugin.cpp)
target_compile_definitions(ReverseStutter PUBLIC
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(ReverseStutter
    PRIVATE juce::juce_audio_utils
    PUBLIC juce::juce_recommended_config_flags)
