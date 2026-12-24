cmake_minimum_required(VERSION 3.24)
set(AUDIO_WRAPPER_VERSION "0.1.1" CACHE STRING "Version embedded in the VST3 bundle")
project(AudIoWrapper VERSION ${AUDIO_WRAPPER_VERSION} LANGUAGES C CXX)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "AudIO Wrapper requires Windows x64.")
endif()
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/external/aud-io/src/aud_io.cpp")
    message(FATAL_ERROR "Run git submodule update --init --recursive before configuring.")
endif()

include(FetchContent)
FetchContent_Declare(JUCE
    URL https://codeload.github.com/juce-framework/JUCE/tar.gz/refs/tags/9.0.7
    URL_HASH SHA256=3c05d36036cd218d4102183e202175a73560b97b083ae3b31a39e02ea012d4d9)
FetchContent_MakeAvailable(JUCE)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Use the SDK's static configuration so the host never has to locate a separate DLL.
add_library(AudIO STATIC external/aud-io/src/aud_io.cpp)
target_compile_features(AudIO PUBLIC cxx_std_20)
target_include_directories(AudIO PUBLIC external/aud-io/include)
target_compile_definitions(AudIO PUBLIC AUD_IO_STATIC)
target_link_libraries(AudIO PRIVATE bcrypt advapi32 shell32 ole32)

juce_add_plugin(AudIoWrapper
    COMPANY_NAME "reon-nynes"
    COMPANY_EMAIL "reon.nynes@gmail.com"
    COMPANY_WEBSITE "https://github.com/reon-nynes/aud-io-vst-wrapper"
    BUNDLE_ID "com.audiowrapper.vst3"
    PLUGIN_MANUFACTURER_CODE Aiow
    PLUGIN_CODE Aios
    PRODUCT_NAME "AudIO Wrapper"
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    FORMATS VST3
    VST3_CATEGORIES Fx Tools)
target_sources(AudIoWrapper PRIVATE Source/PluginProcessor.cpp Source/PluginEditor.cpp)
target_compile_definitions(AudIoWrapper PUBLIC
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(AudIoWrapper
    PRIVATE juce::juce_audio_processors
    PUBLIC AudIO juce::juce_recommended_config_flags)

get_target_property(bundle AudIoWrapper_VST3 JUCE_PLUGIN_ARTEFACT_FILE)
add_custom_command(TARGET AudIoWrapper_VST3 POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE" "${bundle}/Contents/Resources/GPL-3.0.txt"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/external/aud-io/LICENSE" "${bundle}/Contents/Resources/AudIO-LICENSE.txt"
    VERBATIM)

option(BUILD_TESTING "Build the AudIO routing tests" OFF)
if(BUILD_TESTING)
    enable_testing()
    add_executable(PluginTests Tests/PluginTests.cpp)
    target_include_directories(PluginTests PRIVATE Source $<TARGET_PROPERTY:AudIoWrapper,INCLUDE_DIRECTORIES>)
    target_link_libraries(PluginTests PRIVATE AudIoWrapper)
    add_test(NAME PluginTests COMMAND PluginTests)
endif()
