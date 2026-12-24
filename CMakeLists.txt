cmake_minimum_required(VERSION 3.22)

# build.cmd builds both. cmake --build on its own only builds Debug, unless --config says otherwise.
# Set before project(), which reads it.
set(CMAKE_CONFIGURATION_TYPES Debug Release CACHE STRING "" FORCE)

project(CrateSnip VERSION 0.1.0)

set(CMAKE_CXX_STANDARD 20)

option(CRATE_SNIP_BUILD_TESTS "Build the CrateSnip tests" OFF)

add_subdirectory(libs/JUCE)

juce_add_gui_app(CrateSnip
    COMPANY_NAME "Jack"
    PRODUCT_NAME "CrateSnip"
    NEEDS_WEB_BROWSER FALSE
    NEEDS_CURL FALSE)

target_sources(CrateSnip
    PRIVATE
        src/WindowsAudio.cpp
        src/WindowsAudio.h
        src/FlacExport.cpp
        src/FlacExport.h
        src/FoobarControl.h
        src/FoobarRemote.cpp
        src/FoobarRemote.h
        src/EditorComponent.cpp
        src/EditorComponent.h
        src/AiffAudio.cpp
        src/AiffAudio.h
        src/ExportController.cpp
        src/ExportController.h
        src/Gapless.cpp
        src/Gapless.h
        src/Mp3Frames.cpp
        src/Mp3Frames.h
        src/Mp3Reader.cpp
        src/Mp3Reader.h
        src/PreviewPlayer.cpp
        src/PreviewPlayer.h
        src/LaunchRequest.cpp
        src/LaunchRequest.h
        src/Main.cpp
        src/Region.cpp
        src/Region.h
        src/RegionAudio.cpp
        src/RegionAudio.h
        src/RegionExport.cpp
        src/RegionExport.h
        src/RegionPreview.cpp
        src/RegionPreview.h
        src/SourceFile.cpp
        src/SourceFile.h
        src/StereoDownmix.cpp
        src/StereoDownmix.h
        src/SurroundChannels.cpp
        src/SurroundChannels.h
        src/TemporaryExport.cpp
        src/TemporaryExport.h
        src/Mp3PreviewLoader.cpp
        src/Mp3PreviewLoader.h
        src/WaveformView.cpp
        src/WaveformView.h)

target_compile_definitions(CrateSnip
    PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:CrateSnip,JUCE_PRODUCT_NAME>"
        JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:CrateSnip,JUCE_VERSION>")

target_link_libraries(CrateSnip
    PRIVATE
        juce::juce_audio_utils
        mfuuid
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

if(CRATE_SNIP_BUILD_TESTS)
    juce_add_console_app(CrateSnipTests PRODUCT_NAME "CrateSnipTests")

    target_sources(CrateSnipTests
        PRIVATE
            src/WindowsAudio.cpp
            src/FlacExport.cpp
            src/FoobarRemote.cpp
            src/EditorComponent.cpp
            src/AiffAudio.cpp
            src/ExportController.cpp
            src/Gapless.cpp
            src/Mp3Frames.cpp
            src/Mp3Reader.cpp
            src/PreviewPlayer.cpp
            src/LaunchRequest.cpp
            src/Region.cpp
            src/RegionAudio.cpp
            src/RegionExport.cpp
            src/RegionPreview.cpp
            src/SourceFile.cpp
            src/StereoDownmix.cpp
            src/SurroundChannels.cpp
            src/TemporaryExport.cpp
            src/Mp3PreviewLoader.cpp
            src/WaveformView.cpp
            tests/AacAudioTests.cpp
            tests/AudioFormatProbe.cpp
            tests/EditorComponentTests.cpp
            tests/FoobarRemoteTests.cpp
            tests/GaplessTests.cpp
            tests/LaunchRequestTests.cpp
            tests/RegionAudioTests.cpp
            tests/WaveformAlignmentProbe.cpp
            tests/WaveformViewTests.cpp)

    target_include_directories(CrateSnipTests PRIVATE src)

    target_compile_definitions(CrateSnipTests
        PRIVATE
            JUCE_WEB_BROWSER=0
            JUCE_USE_CURL=0)

    target_link_libraries(CrateSnipTests
        PRIVATE
            juce::juce_audio_utils
            mfuuid
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)
endif()
