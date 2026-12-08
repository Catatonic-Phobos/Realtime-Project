cmake_minimum_required(VERSION 3.20)
project(AsioMixer6Ch LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ASIO Driver DLL: thin IPC client. The engine lives in PatchbayTray.exe.
add_library(AsioMixer6Ch SHARED
    src/dllmain.cpp
    src/asio_driver.cpp
    src/AsioMixer6Ch.def
)

target_include_directories(AsioMixer6Ch PRIVATE src)

target_link_libraries(AsioMixer6Ch PRIVATE
    ole32
    uuid
    user32
    avrt
)

# PatchbayTray: autostart host process. Owns the WASAPI engine, the patchbay
# state and the mixer GUI, and serves the ASIO driver over shared memory + pipe.
add_executable(PatchbayTray WIN32
    src/tray_main.cpp
    src/ipc_server.cpp
    src/mixer_gui.cpp
    src/wasapi_engine.cpp
)

target_include_directories(PatchbayTray PRIVATE src)

target_link_libraries(PatchbayTray PRIVATE
    ole32
    uuid
    avrt
    mmdevapi
    gdi32
    gdiplus
    user32
    comctl32
    comdlg32
    winmm
    shell32
)
