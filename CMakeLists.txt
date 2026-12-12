cmake_minimum_required(VERSION 3.20)
project(AsioMixer6Ch LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# i18n string tables carry non-ASCII text (Cyrillic, CJK, Arabic, Devanagari);
# /utf-8 makes MSVC read sources as UTF-8 regardless of the system code page.
if(MSVC)
    add_compile_options(/utf-8)
endif()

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
    src/ui_common.cpp
    src/midi_panel.cpp
    src/display_panel.cpp
    src/tuner.cpp
    src/wasapi_engine.cpp
    src/update_check.cpp
    src/midi_engine.cpp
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
    winhttp
    ws2_32
)

# MIDI backend self-test (build on demand: --target midi_selftest)
add_executable(midi_selftest EXCLUDE_FROM_ALL
    tests/midi_selftest.cpp
    src/midi_engine.cpp
)
target_include_directories(midi_selftest PRIVATE src)
target_link_libraries(midi_selftest PRIVATE winmm ws2_32 avrt)

# Off-screen render of the mixer, to prove drawing refactors change no pixel
add_executable(ui_snapshot EXCLUDE_FROM_ALL
    tests/ui_snapshot.cpp
    src/ui_common.cpp
    src/midi_panel.cpp
    src/display_panel.cpp
    src/tuner.cpp
    src/midi_engine.cpp
    src/wasapi_engine.cpp
    src/update_check.cpp
)
target_include_directories(ui_snapshot PRIVATE src)
target_link_libraries(ui_snapshot PRIVATE
    ole32 uuid avrt mmdevapi gdi32 gdiplus user32 comctl32 comdlg32 winmm shell32 winhttp ws2_32)

# Regression test: open/close the panel repeatedly inside one process
add_executable(panel_reopen EXCLUDE_FROM_ALL
    tests/panel_reopen.cpp
    src/mixer_gui.cpp
    src/ui_common.cpp
    src/midi_panel.cpp
    src/display_panel.cpp
    src/tuner.cpp
    src/midi_engine.cpp
    src/wasapi_engine.cpp
    src/update_check.cpp
)
target_include_directories(panel_reopen PRIVATE src)
target_compile_options(panel_reopen PRIVATE /Zi)
target_link_options(panel_reopen PRIVATE /DEBUG)
target_link_libraries(panel_reopen PRIVATE
    ole32 uuid avrt mmdevapi gdi32 gdiplus user32 comctl32 comdlg32 winmm shell32 winhttp ws2_32 dbghelp)

# Pitch detector self-test (build on demand: --target tuner_test)
add_executable(tuner_test EXCLUDE_FROM_ALL
    tests/tuner_test.cpp
    src/tuner.cpp
)
target_include_directories(tuner_test PRIVATE src)

# EQ DSP self-test (build on demand: --target eq_test)
add_executable(eq_test EXCLUDE_FROM_ALL tests/eq_test.cpp)
target_include_directories(eq_test PRIVATE src)

# EQ delay / CPU measurement (build on demand: --target eq_latency)
add_executable(eq_latency EXCLUDE_FROM_ALL tests/eq_latency.cpp)
target_include_directories(eq_latency PRIVATE src)
