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
    src/tray.rc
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

# 16-bit conversion measurement (build on demand: --target quant_test)
add_executable(quant_test EXCLUDE_FROM_ALL tests/quant_test.cpp)
target_include_directories(quant_test PRIVATE src)

# Capture endpoint probe (build on demand: --target cap_probe)
add_executable(cap_probe EXCLUDE_FROM_ALL tests/cap_probe.cpp)
target_include_directories(cap_probe PRIVATE src)
target_link_libraries(cap_probe PRIVATE avrt ole32 winmm)

# Logger behaviour (build on demand: --target log_test)
add_executable(log_test EXCLUDE_FROM_ALL tests/log_test.cpp)
target_include_directories(log_test PRIVATE src)

# Cost of one open/append/close log line (build on demand: --target log_cost)
add_executable(log_cost EXCLUDE_FROM_ALL tests/log_cost.cpp)

# Headless engine bench (build on demand: --target engine_bench)
add_executable(engine_bench EXCLUDE_FROM_ALL tests/engine_bench.cpp src/wasapi_engine.cpp)
target_include_directories(engine_bench PRIVATE src)
target_link_libraries(engine_bench PRIVATE ole32 uuid avrt mmdevapi user32 winmm shell32 ws2_32)

# Engine + real panel + MIDI like the tray (build on demand: --target panel_bench)
add_executable(panel_bench EXCLUDE_FROM_ALL tests/panel_bench.cpp src/mixer_gui.cpp src/ui_common.cpp
    src/midi_panel.cpp src/display_panel.cpp src/tuner.cpp src/midi_engine.cpp src/wasapi_engine.cpp src/update_check.cpp)
target_include_directories(panel_bench PRIVATE src)
target_link_libraries(panel_bench PRIVATE ole32 uuid avrt mmdevapi gdi32 gdiplus user32 comctl32 comdlg32 winmm shell32 winhttp ws2_32)

# Endpoint volume dump (build on demand: --target vol_query)
add_executable(vol_query EXCLUDE_FROM_ALL tests/vol_query.cpp)
target_link_libraries(vol_query PRIVATE ole32 uuid)

# Delay/correlation between two WAV dumps (build on demand: --target xcorr)
add_executable(xcorr EXCLUDE_FROM_ALL tests/xcorr.cpp)

# Plain tone playback in several WASAPI modes (build on demand: --target out_probe)
add_executable(out_probe EXCLUDE_FROM_ALL tests/out_probe.cpp)
target_include_directories(out_probe PRIVATE src)
target_link_libraries(out_probe PRIVATE avrt ole32 winmm)

# Real engine fed with a simple tone through the Return strip (build on demand: --target tone_bench)
add_executable(tone_bench EXCLUDE_FROM_ALL tests/tone_bench.cpp src/wasapi_engine.cpp)
target_include_directories(tone_bench PRIVATE src)
target_link_libraries(tone_bench PRIVATE ole32 uuid avrt mmdevapi user32 winmm shell32 ws2_32)

# Two strips on one endpoint (build on demand: --target share_test)
add_executable(share_test EXCLUDE_FROM_ALL tests/share_test.cpp src/wasapi_engine.cpp)
target_include_directories(share_test PRIVATE src)
target_link_libraries(share_test PRIVATE ole32 uuid avrt mmdevapi user32 winmm shell32 ws2_32)

# The user's screen layout (build on demand: --target layout_test)
add_executable(layout_test EXCLUDE_FROM_ALL tests/layout_test.cpp src/wasapi_engine.cpp)
target_include_directories(layout_test PRIVATE src)
target_link_libraries(layout_test PRIVATE ole32 uuid avrt mmdevapi user32 winmm shell32 ws2_32)

# IN 1 / OUT 1 pinned to the VB-Cable (build on demand: --target pin_test)
add_executable(pin_test EXCLUDE_FROM_ALL tests/pin_test.cpp src/wasapi_engine.cpp)
target_include_directories(pin_test PRIVATE src)
target_link_libraries(pin_test PRIVATE ole32 uuid avrt mmdevapi user32 winmm shell32 ws2_32)

# Noise gate self-test (build on demand: --target gate_test)
add_executable(gate_test EXCLUDE_FROM_ALL tests/gate_test.cpp)
target_include_directories(gate_test PRIVATE src)

# Capture clock follower (build on demand: --target clock_test)
add_executable(clock_test EXCLUDE_FROM_ALL tests/clock_test.cpp)
target_include_directories(clock_test PRIVATE src)

# WAV level reader for the dump recorder (build on demand: --target wav_level)
add_executable(wav_level EXCLUDE_FROM_ALL tests/wav_level.cpp)

# Output compressor/limiter self-test (build on demand: --target dyn_test)
add_executable(dyn_test EXCLUDE_FROM_ALL tests/dyn_test.cpp)
target_include_directories(dyn_test PRIVATE src)
