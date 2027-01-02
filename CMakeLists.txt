# SampleCloud Beats: 64 pads playing sounds from sample.cloud, like the site's pads page.
# Native CLAP; VST3 (and AUv2 on macOS) through clap-wrapper.
#
# Targets:
#   SampleCloudBeats-impl   static library with the whole plugin (CLAP API)
#   SampleCloudBeats_clap   SampleCloud Beats.clap
#   SampleCloudBeats_vst3   SampleCloud Beats.vst3
#   SampleCloudBeats_auv2   SampleCloud Beats.component (macOS)
#   SampleCloudBeats_standalone   SampleCloud Beats.exe / .app: the plugin with audio and MIDI settings
#   scbeats_test_host       plays notes through the built .clap and checks what comes out (ctest)
#   scbeats_cloud_check     the kit code against sample.cloud with the signed-in account (by hand)
#   scbeats_undo_test       undo and redo of the kit (ctest)
#   scbeats_kit_test        site kits kept and played, Loop Mixer fits (ctest)
#   scbeats_kit_file_test   opening .json files as kits (ctest)
#   scbeats_live_test       pads on the grid: starts, repeats, stops (ctest)
#   scbeats_lights_test     the pad lights, with a stand-in for the SMC-PAD (ctest)
#   scbeats_mcp_test        the MCP server and its tools over HTTP, without sample.cloud (ctest)
#
# Windows and macOS have the editor; Linux builds without one. On macOS build a universal binary with
# -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64". Packaging: packaging/windows, packaging/macos.

cmake_minimum_required(VERSION 3.21)
# std::filesystem needs macOS 10.15.
set(CMAKE_OSX_DEPLOYMENT_TARGET "10.15" CACHE STRING "Minimum macOS version")
project(SampleCloudBeats VERSION 0.3.26 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# The static libraries end up inside a shared plugin module.
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set_property(GLOBAL PROPERTY USE_FOLDERS ON)
# Static MSVC runtime: the plugin needs no VC++ redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
if(APPLE)
    enable_language(OBJC OBJCXX)
    set(CMAKE_OBJCXX_STANDARD 17)
    set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
endif()

include(cmake/Dependencies.cmake)

set(SCBEATS_VERSION ${PROJECT_VERSION})
set(SCBEATS_NAME "SampleCloud Beats")
set(SCBEATS_ID "cloud.sample.beats")
set(SCBEATS_VENDOR "sample.cloud")
set(SCBEATS_AUTHOR "Oleg Sharonov")
set(SCBEATS_URL "https://sample.cloud/pads")
set(SCBEATS_DEFAULT_SIZE "1280x760") # EditorWindow::kDefaultWidth / kDefaultHeight
# Public OAuth client of the official sample.cloud plugins (device flow, no secret). Modified builds
# that sign in to sample.cloud should ask for a client id of their own (see TRADEMARKS.md).
set(SCBEATS_OAUTH_CLIENT_ID "app_01M936G6Y5F4ZV20508K5Y4NCC" CACHE STRING "sample.cloud OAuth client id")
# Shared with SampleCloud Player, so one sign-in serves both.
set(SCBEATS_TOKEN_STORE_NAME "SampleCloud Player")
string(TIMESTAMP SCBEATS_YEAR "%Y")

configure_file(src/plugin_info.h.in ${CMAKE_CURRENT_BINARY_DIR}/generated/plugin_info.h @ONLY)
include(cmake/EmbedFiles.cmake)
set(SCBEATS_FONT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/resources/fonts)
scbeats_embed_files(${CMAKE_CURRENT_BINARY_DIR}/generated/embedded_files.cpp
    FontRegular ${SCBEATS_FONT_DIR}/IBMPlexSansCondensed-Regular.ttf
    FontMedium ${SCBEATS_FONT_DIR}/IBMPlexSansCondensed-Medium.ttf
    FontSemiBold ${SCBEATS_FONT_DIR}/IBMPlexSansCondensed-SemiBold.ttf)

function(scbeats_set_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8 /wd4100)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wno-unused-parameter)
    endif()
endfunction()

set(SCBEATS_SOURCES
    src/audio_file.cpp
    src/audio_file.h
    src/beats_plugin.cpp
    src/beats_plugin.h
    src/clap_host_requests.h
    src/cloud_session.cpp
    src/cloud_session.h
    src/editor_platform.h
    src/editor_window.h
    src/engine.cpp
    src/engine.h
    src/engine_live.cpp
    src/fx.cpp
    src/fx.h
    src/kit.cpp
    src/kit.h
    src/mcp/listen.cpp
    src/mcp/listen.h
    src/mcp/mcp_hub.cpp
    src/mcp/mcp_hub.h
    src/mcp/mcp_server.cpp
    src/mcp/mcp_server.h
    src/mcp/sound_analysis.cpp
    src/mcp/sound_analysis.h
    src/midi_io.h
    src/offline_render.cpp
    src/offline_render.h
    src/pad_lights.cpp
    src/pad_lights.h
    src/standalone_setup.cpp
    src/standalone_setup.h
    src/params.cpp
    src/params.h
    src/pattern.cpp
    src/pattern.h
    src/plugin_entry.cpp
    src/plugin_entry.h
    src/plugin_info.h.in
    src/settings.cpp
    src/settings.h
    src/loop_render.cpp
    src/stretch.cpp
    src/stretch.h
)

if(WIN32 OR APPLE)
    list(APPEND SCBEATS_SOURCES
        src/editor_ui.cpp
        src/editor_ui.h
        src/embedded_files.h
        ${CMAKE_CURRENT_BINARY_DIR}/generated/embedded_files.cpp)
endif()
if(WIN32)
    list(APPEND SCBEATS_SOURCES src/win32/editor_platform_win32.cpp src/win32/editor_window_win32.cpp src/win32/midi_io_win32.cpp)
elseif(APPLE)
    list(APPEND SCBEATS_SOURCES src/mac/editor_platform_mac.mm src/mac/editor_window_mac.mm src/mac/midi_io_mac.cpp)
else()
    # Linux: no editor window yet (the UI itself is portable ImGui).
    message(STATUS "SampleCloud Beats: building without a GUI on this platform")
    list(APPEND SCBEATS_SOURCES src/editor_none.cpp)
endif()

add_library(SampleCloudBeats-impl STATIC ${SCBEATS_SOURCES})
target_include_directories(SampleCloudBeats-impl PRIVATE src ${CMAKE_CURRENT_BINARY_DIR}/generated ${dr_libs_SOURCE_DIR} ${stb_SOURCE_DIR})
target_link_libraries(SampleCloudBeats-impl
    PUBLIC clap clap-wrapper-extensions
    PRIVATE samplecloud::samplecloud scbeats_httplib)
if(WIN32)
    target_link_libraries(SampleCloudBeats-impl PRIVATE scbeats_imgui ole32 shell32 uuid bcrypt winmm comctl32)
    set(SCBEATS_ORANGATOR_SDK "${CMAKE_CURRENT_SOURCE_DIR}/../orangator3/include" CACHE PATH "Optional Orangator SDK include directory")
    set(SCBEATS_ORANGATOR_RUNTIME "" CACHE PATH "Optional directory with orangator.dll and patches to bundle on Windows")
    if(SCBEATS_ORANGATOR_SDK AND EXISTS "${SCBEATS_ORANGATOR_SDK}/orangator/editor.h")
        set(SCBEATS_WITH_ORANGATOR ON)
        target_sources(SampleCloudBeats-impl PRIVATE src/win32/orangator.cpp src/win32/orangator.h)
        target_include_directories(SampleCloudBeats-impl PRIVATE "${SCBEATS_ORANGATOR_SDK}")
        target_compile_definitions(SampleCloudBeats-impl PUBLIC SCBEATS_ORANGATOR=1)
    endif()
    target_compile_definitions(SampleCloudBeats-impl PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
elseif(APPLE)
    find_package(Threads REQUIRED)
    target_link_libraries(SampleCloudBeats-impl PRIVATE scbeats_imgui Threads::Threads
        "-framework Cocoa" "-framework CoreMIDI" "-framework Metal" "-framework QuartzCore")
    target_compile_options(SampleCloudBeats-impl PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
    # Objective-C class names are process-wide: suffix them with the version (editor_window_mac.mm).
    target_compile_definitions(SampleCloudBeats-impl PRIVATE SCBEATS_OBJC_SUFFIX=_${SCBEATS_OBJC_SUFFIX})
else()
    find_package(Threads REQUIRED)
    target_link_libraries(SampleCloudBeats-impl PRIVATE Threads::Threads)
endif()
if(NOT WIN32 AND NOT APPLE)
    set_target_properties(SampleCloudBeats-impl PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
endif()
scbeats_set_warnings(SampleCloudBeats-impl)
set_target_properties(SampleCloudBeats-impl PROPERTIES FOLDER plugin)
# third-party single-file decoders: their own warnings are not ours
set_source_files_properties(src/audio_file.cpp PROPERTIES COMPILE_OPTIONS "$<IF:$<CXX_COMPILER_ID:MSVC>,/W0,-w>")

set(SCBEATS_FORMATS CLAP VST3)
if(APPLE)
    list(APPEND SCBEATS_FORMATS AUV2)
endif()

make_clapfirst_plugins(
    TARGET_NAME SampleCloudBeats
    IMPL_TARGET SampleCloudBeats-impl
    OUTPUT_NAME "${SCBEATS_NAME}"
    ENTRY_SOURCE src/clap_entry.cpp
    BUNDLE_IDENTIFIER "${SCBEATS_ID}"
    BUNDLE_VERSION "${SCBEATS_VERSION}"
    COPY_AFTER_BUILD FALSE
    WINDOWS_FOLDER_VST3 TRUE # VST3 3.7 bundle layout; the Steinberg validator rejects single-file .vst3
    PLUGIN_FORMATS ${SCBEATS_FORMATS}
    ASSET_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins"
    AUV2_MANUFACTURER_NAME "sample.cloud"
    AUV2_MANUFACTURER_CODE "SmCl"
    AUV2_SUBTYPE_CODE "ScBt"
    AUV2_INSTRUMENT_TYPE "aumu"
    # the app: clap-wrapper's standalone host (audio and MIDI settings) around the plugin
    STANDALONE_CONFIGURATIONS standalone "${SCBEATS_NAME}" "${SCBEATS_ID}"
    STANDALONE_WINDOW_SIZE "${SCBEATS_DEFAULT_SIZE}"
    STANDALONE_BACKGROUND_COLOR "#0D1015"
    # the app's icon (drawn by tools/make_icon.py)
    STANDALONE_WINDOWS_ICON "${CMAKE_CURRENT_SOURCE_DIR}/resources/icon/beats.ico"
    STANDALONE_MACOS_ICON "${CMAKE_CURRENT_SOURCE_DIR}/resources/icon/beats.icns"
)
if(APPLE AND TARGET SampleCloudBeats_standalone)
    # clap-wrapper copies the icon in as Resources/Icon.icns but leaves CFBundleIconFile empty
    add_custom_command(TARGET SampleCloudBeats_standalone POST_BUILD
        COMMAND plutil -replace CFBundleIconFile -string Icon "$<TARGET_FILE_DIR:SampleCloudBeats_standalone>/../Info.plist")
endif()
foreach(t SampleCloudBeats_clap SampleCloudBeats_vst3 SampleCloudBeats_auv2 SampleCloudBeats_standalone SampleCloudBeats_all)
    if(TARGET ${t})
        set_target_properties(${t} PROPERTIES FOLDER plugin)
    endif()
endforeach()
if(MSVC)
    set_property(DIRECTORY ${PROJECT_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT scbeats_test_host)
endif()

# A portable runtime beside the actual module. No registration or global DLL lookup.
function(scbeats_add_orangator target)
    if(SCBEATS_WITH_ORANGATOR AND SCBEATS_ORANGATOR_RUNTIME)
        if(NOT EXISTS "${SCBEATS_ORANGATOR_RUNTIME}/orangator.dll" OR NOT IS_DIRECTORY "${SCBEATS_ORANGATOR_RUNTIME}/patches")
            message(FATAL_ERROR "SCBEATS_ORANGATOR_RUNTIME needs orangator.dll and patches/")
        endif()
        set(dest "$<TARGET_FILE_DIR:${target}>/Orangator")
        # Also refresh when only the external DLL or a preset was rebuilt.
        add_custom_target(${target}_orangator
            COMMAND ${CMAKE_COMMAND} -E make_directory "${dest}"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SCBEATS_ORANGATOR_RUNTIME}/orangator.dll" "${dest}/orangator.dll"
            COMMAND ${CMAKE_COMMAND} -E copy_directory "${SCBEATS_ORANGATOR_RUNTIME}/patches" "${dest}/patches"
            VERBATIM)
        set_target_properties(${target}_orangator PROPERTIES FOLDER plugin)
        add_dependencies(${target} ${target}_orangator)
    endif()
endfunction()
if(WIN32)
    foreach(t SampleCloudBeats_clap SampleCloudBeats_vst3 SampleCloudBeats_standalone)
        if(TARGET ${t})
            scbeats_add_orangator(${t})
        endif()
    endforeach()
endif()

# --- test host ---
option(SCBEATS_BUILD_TESTS "Build scbeats_test_host and register the ctest" ON)
if(SCBEATS_BUILD_TESTS)
    enable_testing()
    add_executable(scbeats_test_host tools/scbeats_test_host.cpp)
    target_link_libraries(scbeats_test_host PRIVATE clap clap-wrapper-extensions)
    target_include_directories(scbeats_test_host PRIVATE src) # params.h: the parameter ids
    if(WIN32)
        target_link_libraries(scbeats_test_host PRIVATE shell32)
    else()
        target_link_libraries(scbeats_test_host PRIVATE ${CMAKE_DL_LIBS})
    endif()
    scbeats_set_warnings(scbeats_test_host)
    set_target_properties(scbeats_test_host PROPERTIES FOLDER tools)
    add_dependencies(scbeats_test_host SampleCloudBeats_clap)
    if(APPLE)
        set(SCBEATS_CLAP_PATH "$<TARGET_BUNDLE_DIR:SampleCloudBeats_clap>")
    else()
        set(SCBEATS_CLAP_PATH "$<TARGET_FILE:SampleCloudBeats_clap>")
    endif()
    # development check of the kit code against sample.cloud with the signed-in account: not a ctest
    add_executable(scbeats_cloud_check tools/scbeats_cloud_check.cpp)
    target_link_libraries(scbeats_cloud_check PRIVATE SampleCloudBeats-impl samplecloud::samplecloud)
    target_include_directories(scbeats_cloud_check PRIVATE src ${CMAKE_CURRENT_BINARY_DIR}/generated)
    if(WIN32)
        target_compile_definitions(scbeats_cloud_check PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    set_target_properties(scbeats_cloud_check PROPERTIES FOLDER tools)

    add_executable(scbeats_undo_test tools/scbeats_undo_test.cpp)
    target_link_libraries(scbeats_undo_test PRIVATE SampleCloudBeats-impl samplecloud::samplecloud)
    target_include_directories(scbeats_undo_test PRIVATE src ${CMAKE_CURRENT_BINARY_DIR}/generated)
    if(WIN32)
        target_compile_definitions(scbeats_undo_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    set_target_properties(scbeats_undo_test PROPERTIES FOLDER tools)
    add_test(NAME scbeats_undo COMMAND scbeats_undo_test)

    add_executable(scbeats_kit_file_test tools/scbeats_kit_file_test.cpp)
    target_link_libraries(scbeats_kit_file_test PRIVATE SampleCloudBeats-impl samplecloud::samplecloud)
    target_include_directories(scbeats_kit_file_test PRIVATE src ${CMAKE_CURRENT_BINARY_DIR}/generated)
    if(WIN32)
        target_compile_definitions(scbeats_kit_file_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    set_target_properties(scbeats_kit_file_test PROPERTIES FOLDER tools)
    add_test(NAME scbeats_kit_file COMMAND scbeats_kit_file_test)
    set_tests_properties(scbeats_kit_file PROPERTIES ENVIRONMENT "SAMPLECLOUD_API=http://127.0.0.1:1")

    add_executable(scbeats_kit_test tools/scbeats_kit_test.cpp)
    target_link_libraries(scbeats_kit_test PRIVATE SampleCloudBeats-impl samplecloud::samplecloud)
    target_include_directories(scbeats_kit_test PRIVATE src ${CMAKE_CURRENT_BINARY_DIR}/generated)
    if(WIN32)
        target_compile_definitions(scbeats_kit_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    set_target_properties(scbeats_kit_test PROPERTIES FOLDER tools)
    add_test(NAME scbeats_kit COMMAND scbeats_kit_test)

    add_executable(scbeats_live_test tools/scbeats_live_test.cpp)
    target_link_libraries(scbeats_live_test PRIVATE SampleCloudBeats-impl samplecloud::samplecloud)
    target_include_directories(scbeats_live_test PRIVATE src ${CMAKE_CURRENT_BINARY_DIR}/generated)
    if(WIN32)
        target_compile_definitions(scbeats_live_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    set_target_properties(scbeats_live_test PROPERTIES FOLDER tools)
    add_test(NAME scbeats_live COMMAND scbeats_live_test)
    set_tests_properties(scbeats_live PROPERTIES ENVIRONMENT "SAMPLECLOUD_API=http://127.0.0.1:1")

    add_executable(scbeats_lights_test tools/scbeats_lights_test.cpp)
    target_link_libraries(scbeats_lights_test PRIVATE SampleCloudBeats-impl samplecloud::samplecloud)
    target_include_directories(scbeats_lights_test PRIVATE src ${CMAKE_CURRENT_BINARY_DIR}/generated)
    if(WIN32)
        target_compile_definitions(scbeats_lights_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    set_target_properties(scbeats_lights_test PROPERTIES FOLDER tools)
    add_test(NAME scbeats_lights COMMAND scbeats_lights_test)

    add_executable(scbeats_mcp_test tools/scbeats_mcp_test.cpp)
    target_link_libraries(scbeats_mcp_test PRIVATE SampleCloudBeats-impl samplecloud::samplecloud scbeats_httplib)
    target_include_directories(scbeats_mcp_test PRIVATE src ${CMAKE_CURRENT_BINARY_DIR}/generated)
    if(WIN32)
        target_compile_definitions(scbeats_mcp_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    set_target_properties(scbeats_mcp_test PROPERTIES FOLDER tools)
    add_test(NAME scbeats_mcp COMMAND scbeats_mcp_test "${CMAKE_BINARY_DIR}/test_mcp")
    set_tests_properties(scbeats_mcp PROPERTIES ENVIRONMENT
        "SAMPLECLOUD_API=http://127.0.0.1:1;SCBEATS_MCP_PORT=48768;SCBEATS_MCP_TOKEN=scbeats-mcp-test-token")

    if(SCBEATS_WITH_ORANGATOR AND SCBEATS_ORANGATOR_RUNTIME)
        add_executable(scbeats_orangator_test tools/scbeats_orangator_test.cpp)
        target_link_libraries(scbeats_orangator_test PRIVATE SampleCloudBeats-impl samplecloud::samplecloud)
        target_include_directories(scbeats_orangator_test PRIVATE src ${CMAKE_CURRENT_BINARY_DIR}/generated)
        target_compile_definitions(scbeats_orangator_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        set_target_properties(scbeats_orangator_test PROPERTIES FOLDER tools)
        scbeats_add_orangator(scbeats_orangator_test)
        add_test(NAME scbeats_orangator COMMAND scbeats_orangator_test)
        set_tests_properties(scbeats_orangator PROPERTIES ENVIRONMENT
            "SAMPLECLOUD_API=http://127.0.0.1:1;SCBEATS_ORANGATOR_DIR=${CMAKE_BINARY_DIR}/test_orangator")
    endif()

    add_test(NAME scbeats_render
        COMMAND scbeats_test_host "${SCBEATS_CLAP_PATH}" --out "${CMAKE_BINARY_DIR}/test_render"
        WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
endif()
