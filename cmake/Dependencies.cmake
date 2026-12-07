# Third-party code of SampleCloud Beats, all fetched at configure time.
#
#   clap-wrapper  free-audio/clap-wrapper (MIT); it downloads the CLAP SDK (MIT) and the VST3 SDK
#                 (MIT since 3.8) into the build tree
#   Dear ImGui    ocornut/imgui (MIT); target scbeats_imgui with this OS' backends
#   samplecloud   samplecloud-cpp (MIT), the sample.cloud API client; it fetches nlohmann/json (MIT)
#                 and uses libcurl on macOS and Linux
#   dr_libs       mackron/dr_libs (public domain / MIT-0): WAV, AIFF, FLAC and MP3 decoding
#   stb           nothings/stb (public domain / MIT): stb_vorbis for Ogg Vorbis
#
# Offline builds: FETCHCONTENT_SOURCE_DIR_<NAME> pointing at local checkouts, CLAP_SDK_ROOT and
# VST3_SDK_ROOT, and CLAP_WRAPPER_DOWNLOAD_DEPENDENCIES=OFF.

include_guard(GLOBAL)
include(FetchContent)

# --- clap-wrapper (+ CLAP SDK, VST3 SDK) ---
set(CLAP_WRAPPER_DOWNLOAD_DEPENDENCIES ON CACHE BOOL "Download CLAP / VST3 SDKs at configure time")
set(CLAP_WRAPPER_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(CLAP_WRAPPER_CXX_STANDARD 17)
FetchContent_Declare(clap-wrapper
    GIT_REPOSITORY https://github.com/free-audio/clap-wrapper.git
    GIT_TAG v0.18.0
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(clap-wrapper)

# --- samplecloud-cpp (+ nlohmann/json) ---
FetchContent_Declare(samplecloud
    GIT_REPOSITORY https://github.com/agorka2000-droid/samplecloud-cpp.git
    GIT_TAG 7e9f6eb4cbb1897472d0d04d0f16c4793c43305f)
FetchContent_MakeAvailable(samplecloud)
foreach(t samplecloud nlohmann_json)
    if(TARGET ${t})
        get_target_property(type ${t} TYPE)
        if(NOT type STREQUAL "INTERFACE_LIBRARY")
            set_target_properties(${t} PROPERTIES FOLDER external)
        endif()
    endif()
endforeach()

# --- audio decoders ---
FetchContent_Declare(dr_libs
    GIT_REPOSITORY https://github.com/mackron/dr_libs.git
    GIT_TAG dfbebc36e7a17a0f9511798c1bd77d96f0e74413
    SOURCE_SUBDIR no-cmake) # headers only: nothing to add_subdirectory
FetchContent_Declare(stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG 1da9ade1e66195252114f5da497f244704a6c58d
    SOURCE_SUBDIR no-cmake)
FetchContent_MakeAvailable(dr_libs stb)

# --- Dear ImGui ---
FetchContent_Declare(imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG v1.91.9b
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(imgui)

add_library(scbeats_imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp)
target_include_directories(scbeats_imgui PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_compile_features(scbeats_imgui PUBLIC cxx_std_17)
set_target_properties(scbeats_imgui PROPERTIES FOLDER external)
if(WIN32)
    target_sources(scbeats_imgui PRIVATE
        ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp)
    target_link_libraries(scbeats_imgui PUBLIC d3d11 dxgi d3dcompiler dwmapi)
elseif(APPLE)
    target_sources(scbeats_imgui PRIVATE ${imgui_SOURCE_DIR}/backends/imgui_impl_metal.mm)
    target_compile_options(scbeats_imgui PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
    target_link_libraries(scbeats_imgui PUBLIC "-framework Metal" "-framework QuartzCore" "-framework Foundation")
else()
    find_package(X11)
    set(OpenGL_GL_PREFERENCE LEGACY)
    find_package(OpenGL)
    if(X11_FOUND AND TARGET OpenGL::GL)
        target_sources(scbeats_imgui PRIVATE ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp)
        target_link_libraries(scbeats_imgui PUBLIC ${CMAKE_DL_LIBS})
    endif()
    set_target_properties(scbeats_imgui PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
endif()
