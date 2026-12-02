cmake_minimum_required(VERSION 3.24)
project(Sight VERSION 3.0 LANGUAGES CXX)

if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Build Sight with MSVC for Windows x64.")
endif()

include(FetchContent)
FetchContent_Declare(imgui_source
    URL https://codeload.github.com/ocornut/imgui/tar.gz/3912b3d9a9c1b3f17431aebafd86d2f40ee6e59c
    URL_HASH SHA256=cd1cd7d279e568217e9caef0d49b2f199edc65cf0b9497712bc422cef5339bc0
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(imgui_source)
set(IMGUI_SDK "${imgui_source_SOURCE_DIR}")

add_library(imgui STATIC
    ${IMGUI_SDK}/imgui.cpp ${IMGUI_SDK}/imgui_draw.cpp
    ${IMGUI_SDK}/imgui_widgets.cpp ${IMGUI_SDK}/imgui_tables.cpp
    ${IMGUI_SDK}/backends/imgui_impl_win32.cpp ${IMGUI_SDK}/backends/imgui_impl_dx10.cpp
    ${IMGUI_SDK}/backends/imgui_impl_dx11.cpp ${IMGUI_SDK}/backends/imgui_impl_dx12.cpp)
target_include_directories(imgui SYSTEM PUBLIC "${IMGUI_SDK}" "${IMGUI_SDK}/backends")
target_compile_definitions(imgui PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(imgui PRIVATE /utf-8)

add_library(Sight MODULE
    src/plugin.cpp src/viewport.cpp src/paths.cpp src/render_dxgi.cpp
    src/render12.cpp src/library.cpp src/menu.cpp src/preferences.cpp src/media.cpp
    src/hud.cpp src/net.cpp src/hook.cpp src/bell.cpp src/exports.def)
target_compile_features(Sight PRIVATE cxx_std_17)
target_compile_definitions(Sight PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(Sight PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/utf-8;/W4;/permissive->")
target_include_directories(Sight PRIVATE src include)
target_link_libraries(Sight PRIVATE imgui d3d10 d3d11 d3d12 dxgi d3dcompiler
    shell32 ole32 windowscodecs shlwapi ws2_32 iphlpapi mfplat mfreadwrite mfuuid xaudio2)
set_target_properties(imgui Sight PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set_target_properties(Sight PROPERTIES SUFFIX ".asi")

install(TARGETS Sight LIBRARY DESTINATION . RUNTIME DESTINATION .)
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/dist/прицелы" DESTINATION . OPTIONAL)
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/dist/колоколы" DESTINATION . OPTIONAL)
