# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.25)

# Match prebuilt x64-windows-static-md (/MD) CommonLibSSE-NG dependency set.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")

project(
    WayfarerAccess
    VERSION 1.0.0
    DESCRIPTION "Complete Skyrim SE/AE/VR Accessibility Suite: Directional Captions, LMS Daltonization, Flash-Limiter, SAPI5 TTS & Safe Combat Slow-Mo"
    LANGUAGES CXX RC
)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(CTest)

find_package(CommonLibSSE CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)

set(WA_WARNINGS /utf-8 /EHsc /Zc:preprocessor /permissive- /W4)

# ---------------------------------------------------------------------------------------------
# WayfarerAccessCore: pure C++23 config, caption feed, narration builders, bitmap font.
# Zero Skyrim / Win32 / D3D11 headers.
# ---------------------------------------------------------------------------------------------
add_library(
    WayfarerAccessCore STATIC
    src/Core/BitmapFont.cpp
    src/Core/CaptionFeed.cpp
    src/Core/Config.cpp
)
target_include_directories(
    WayfarerAccessCore
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_compile_definitions(
    WayfarerAccessCore
    PUBLIC
        NOMINMAX
        WIN32_LEAN_AND_MEAN
)
target_compile_options(WayfarerAccessCore PUBLIC ${WA_WARNINGS})

# ---------------------------------------------------------------------------------------------
# WayfarerSpeech: asynchronous native Windows SAPI5 TTS engine (dedicated STA jthread).
# ---------------------------------------------------------------------------------------------
add_library(
    WayfarerSpeech STATIC
    src/Speech/SpeechEngine.cpp
)
target_include_directories(WayfarerSpeech PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(WayfarerSpeech PUBLIC WayfarerAccessCore ole32)
target_compile_options(WayfarerSpeech PRIVATE ${WA_WARNINGS})

# ---------------------------------------------------------------------------------------------
# WayfarerRendererD3D11: clean-room HLSL 5.0 Daltonization, flash limiter & caption renderer.
# ---------------------------------------------------------------------------------------------
add_library(
    WayfarerRendererD3D11 STATIC
    src/Render/RendererD3D11.cpp
)
target_include_directories(WayfarerRendererD3D11 PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(WayfarerRendererD3D11 PUBLIC WayfarerAccessCore d3d11 dxgi d3dcompiler)
target_compile_options(WayfarerRendererD3D11 PRIVATE ${WA_WARNINGS})

# ---------------------------------------------------------------------------------------------
# WayfarerAccess: zero-ESP, zero-SWF, zero-ImGui SKSE64 multi-runtime accessibility DLL.
# ---------------------------------------------------------------------------------------------
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Plugin/version.rc.in"
    "${CMAKE_CURRENT_BINARY_DIR}/version.rc"
    @ONLY
)

add_commonlibsse_plugin(
    WayfarerAccess
    AUTHOR "WayfarerAccess Contributors"
    VERSION ${PROJECT_VERSION}
    SOURCES
        src/Plugin/AccessRuntime.cpp
        src/Plugin/PluginMain.cpp
        "${CMAKE_CURRENT_BINARY_DIR}/version.rc"
)
target_precompile_headers(WayfarerAccess PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/Plugin/PCH.h")
target_include_directories(
    WayfarerAccess
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(
    WayfarerAccess
    PRIVATE
        WayfarerAccessCore
        WayfarerRendererD3D11
        WayfarerSpeech
        spdlog::spdlog
)
target_compile_options(WayfarerAccess PRIVATE ${WA_WARNINGS} /bigobj $<$<CONFIG:Release>:/Z7>)
target_link_options(
    WayfarerAccess
    PRIVATE
        $<$<CONFIG:Release>:/DEBUG:FULL /OPT:REF /OPT:ICF /PDBALTPATH:%_PDB%>
)

# ---------------------------------------------------------------------------------------------
# WayfarerAccessTest: standalone D3D11 WARP preview generator & SAPI5 voice test tool.
# ---------------------------------------------------------------------------------------------
add_executable(
    WayfarerAccessTest
    src/Cli/PreviewCliMain.cpp
)
target_link_libraries(WayfarerAccessTest PRIVATE WayfarerAccessCore WayfarerRendererD3D11 WayfarerSpeech)
target_compile_options(WayfarerAccessTest PRIVATE ${WA_WARNINGS})

# ---------------------------------------------------------------------------------------------
# Automated tests (Catch2): core logic, narration, D3D11 flash limiter, Daltonize, state restore.
# ---------------------------------------------------------------------------------------------
if(BUILD_TESTING)
    find_package(Catch2 CONFIG REQUIRED)
    include(Catch)

    add_executable(
        WayfarerAccessTests
        tests/TestCoreAccess.cpp
        tests/TestD3D11Access.cpp
    )
    target_link_libraries(WayfarerAccessTests PRIVATE WayfarerAccessCore WayfarerRendererD3D11 Catch2::Catch2WithMain)
    target_compile_options(WayfarerAccessTests PRIVATE ${WA_WARNINGS})
    catch_discover_tests(WayfarerAccessTests)
endif()
