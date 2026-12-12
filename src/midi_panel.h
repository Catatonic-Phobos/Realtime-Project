#pragma once
// MIDI patchbay drawn inside the mixer window: IN strips, OUT strips and cables.
#include <windows.h>
#include "ui_common.h"
#include "midi_engine.h"

struct MidiPanelFonts {
    const Gdiplus::Font* strip;
    const Gdiplus::Font* body;
    const Gdiplus::Font* btn;
};

void DrawMidiPanel(Gdiplus::Graphics& g, const RECT& area, float scale,
                   MidiEngine& midi, const MidiPanelFonts& fonts);

// Handles a left click inside `area` (may open a popup menu on `hwnd`).
void MidiPanelClick(HWND hwnd, POINT pt, const RECT& area, float scale, MidiEngine& midi);

// MIDI patch kept in HKCU\Software\Patchbay\Midi (saved on every change).
void LoadMidiState(MidiEngine& midi);
void SaveMidiState(const MidiEngine& midi);

// Scroll bar thumb drag (the window keeps the mouse captured meanwhile) and
// the mouse wheel over a group. Wheel returns true when it scrolled a group.
bool MidiPanelDragging();
void MidiPanelDrag(POINT pt, const RECT& area, float scale);
void MidiPanelEndDrag();
bool MidiPanelWheel(POINT pt, const RECT& area, float scale, int wheelDelta);

// Test hook: strips that exist and first visible strip of each group.
void MidiPanelSetViewForTest(int countIn, int countOut, int scrollIn, int scrollOut);
