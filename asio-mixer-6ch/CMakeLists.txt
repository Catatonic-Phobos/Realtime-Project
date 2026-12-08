cmake_minimum_required(VERSION 3.20)
project(AsioMixer6Ch LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Build the ASIO Driver DLL (64-bit)
add_library(AsioMixer6Ch SHARED
    src/dllmain.cpp
    src/asio_driver.cpp
    src/wasapi_engine.cpp
    src/mixer_gui.cpp
    src/AsioMixer6Ch.def
)

target_include_directories(AsioMixer6Ch PRIVATE src)

target_link_libraries(AsioMixer6Ch PRIVATE
    ole32
    uuid
    avrt
    mmdevapi
    ksuser
    gdi32
    gdiplus
    user32
    comctl32
    comdlg32
    winmm
)

# Standalone GUI preview/tester executable (lets you test the 6-channel mixer UI without a DAW)
add_executable(MixerPreview WIN32
    src/preview_main.cpp
    src/mixer_gui.cpp
    src/wasapi_engine.cpp
)

target_include_directories(MixerPreview PRIVATE src)

target_link_libraries(MixerPreview PRIVATE
    ole32
    uuid
    avrt
    mmdevapi
    ksuser
    gdi32
    gdiplus
    user32
    comctl32
    comdlg32
    winmm
)
