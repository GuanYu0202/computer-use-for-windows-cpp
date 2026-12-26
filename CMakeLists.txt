cmake_minimum_required(VERSION 3.25)
project(computer-use-for-windows-cpp VERSION 1.0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Release: /MT, Debug: /MTd (zero VC++ Redistributable dependency)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_executable(computer-use-for-windows-cpp
    src/main.cpp
    src/base64.hpp
    src/utf_util.hpp
    src/win_dpi_monitor.hpp
    src/win_window.hpp
    src/win_overlay.hpp
    src/win_capture.hpp
    src/safety.hpp
    src/win_hooks.hpp
    src/win_input.hpp
    src/win_batch.hpp
    src/win_uia.hpp
    app.manifest
    version.rc
)

target_include_directories(computer-use-for-windows-cpp PRIVATE src)

target_include_directories(computer-use-for-windows-cpp SYSTEM PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party"
)

target_compile_definitions(computer-use-for-windows-cpp PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)

if(MSVC)
    target_compile_options(computer-use-for-windows-cpp PRIVATE /utf-8 /W4 /permissive-)
endif()

# Built-in Windows 10/11 OS DLLs only (uuid is a static GUID library)
target_link_libraries(computer-use-for-windows-cpp PRIVATE
    advapi32
    user32
    gdi32
    dwmapi
    shcore
    ole32
    oleaut32
    uuid
    gdiplus
)