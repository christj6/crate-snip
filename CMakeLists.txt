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

set(CRATE_SNIP_SOURCES
    src/AiffAudio.cpp
    src/AiffAudio.h
    src/AudioFormats.cpp
    src/AudioFormats.h
    src/DecodedAudio.cpp
    src/DecodedAudio.h
    src/EditorComponent.cpp
    src/EditorComponent.h
    src/ErrorLog.cpp
    src/ErrorLog.h
    src/ExportController.cpp
    src/ExportController.h
    src/FlacExport.cpp
    src/FlacExport.h
    src/FoobarControl.h
    src/FoobarRemote.cpp
    src/FoobarRemote.h
    src/Gapless.cpp
    src/Gapless.h
    src/LaunchRequest.cpp
    src/LaunchRequest.h
    src/Mp3Frames.cpp
    src/Mp3Frames.h
    src/Mp3Reader.cpp
    src/Mp3Reader.h
    src/Mp3Track.cpp
    src/Mp3Track.h
    src/PcmCache.cpp
    src/PcmCache.h
    src/PreviewLoader.cpp
    src/PreviewLoader.h
    src/PreviewPlayer.cpp
    src/PreviewPlayer.h
    src/Region.cpp
    src/Region.h
    src/RegionAudio.cpp
    src/RegionAudio.h
    src/RegionExport.cpp
    src/RegionExport.h
    src/RegionPanel.cpp
    src/RegionPanel.h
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
    src/TrackSource.cpp
    src/TrackSource.h
    src/WaveformView.cpp
    src/WaveformView.h
    src/WindowsAudio.cpp
    src/WindowsAudio.h)

target_sources(CrateSnip PRIVATE src/Main.cpp ${CRATE_SNIP_SOURCES})

add_custom_target(CheckSourceSize
    COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckSourceSize.cmake"
    COMMENT "Checking CrateSnip source sizes"
    VERBATIM)
add_dependencies(CrateSnip CheckSourceSize)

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
    add_dependencies(CrateSnipTests CheckSourceSize)

    target_sources(CrateSnipTests
        PRIVATE
            ${CRATE_SNIP_SOURCES}
            tests/AudioErrorTests.cpp
            tests/AudioFormatProbe.cpp
            tests/DamagedAudioTests.cpp
            tests/EditorComponentTests.cpp
            tests/ErrorLogTests.cpp
            tests/FoobarRemoteTests.cpp
            tests/GaplessTestSupport.h
            tests/GaplessTests.cpp
            tests/LaunchRequestTests.cpp
            tests/Mp3Benchmarks.cpp
            tests/Mp3FrameTests.cpp
            tests/Mp3PreviewProbe.cpp
            tests/PcmCacheTests.cpp
            tests/PreviewLoaderTests.cpp
            tests/RegionAudioTestHelpers.h
            tests/RegionAudioTests.cpp
            tests/RegionExportTests.cpp
            tests/RegionPreviewTests.cpp
            tests/SequentialCut.h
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
