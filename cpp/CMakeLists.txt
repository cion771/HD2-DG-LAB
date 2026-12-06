cmake_minimum_required(VERSION 3.20)
project(HD2_DG_LAB_CPP LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(IMGUI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui")
set(QRCODE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/qrcodegen")

add_executable(HD2-DG-LAB-cpp WIN32
    src/main.cpp
    src/config.cpp
    src/waves.cpp
    src/detectors.cpp
    src/ramp.cpp
    src/rules.cpp
    src/safety.cpp
    src/device.cpp
    src/sources.cpp
    src/region_picker.cpp
    src/bridge.cpp
    src/update_check.cpp
    src/engine.cpp
    src/ui.cpp
    "${IMGUI_DIR}/imgui.cpp"
    "${IMGUI_DIR}/imgui_draw.cpp"
    "${IMGUI_DIR}/imgui_tables.cpp"
    "${IMGUI_DIR}/imgui_widgets.cpp"
    "${IMGUI_DIR}/imgui_impl_win32.cpp"
    "${IMGUI_DIR}/imgui_impl_dx11.cpp"
    "${QRCODE_DIR}/qrcodegen.cpp"
)

target_include_directories(HD2-DG-LAB-cpp PRIVATE
    src
    "${IMGUI_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party"
    "${QRCODE_DIR}"
)

target_compile_definitions(HD2-DG-LAB-cpp PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)

target_link_libraries(HD2-DG-LAB-cpp PRIVATE
    d3d11
    d3dcompiler
    dxgi
    dwmapi
    ws2_32
    winhttp
    gdi32
    user32
    shell32
)

if(MINGW)
    target_compile_options(HD2-DG-LAB-cpp PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
    target_link_options(HD2-DG-LAB-cpp PRIVATE -municode -static -static-libgcc -static-libstdc++ -Wl,-s)
elseif(MSVC)
    target_compile_options(HD2-DG-LAB-cpp PRIVATE /O2 /W4 /utf-8)
endif()
