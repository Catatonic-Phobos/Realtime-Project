#pragma once
// The Patchb@y display: a small monochrome LCD (160x64 "pixels", two tones)
// in the middle of the MIDI panel, in the spirit of an old sampler screen.
// Pages: HOME (credits) and DEVICE (info on the clicked strip + TUNER).
#include <windows.h>
#include <gdiplus.h>
#include "wasapi_engine.h"
#include "midi_engine.h"

// Set once per frame by the window (either may be null in tests/previews)
void DisplaySetEngines(WasapiEngine* audio, MidiEngine* midi);

// Strip clicks elsewhere in the window select what DEVICE shows
void DisplaySelectAudio(bool isInput, int idx);
void DisplaySelectMidi(bool isInput, int idx);

void DrawDisplay(Gdiplus::Graphics& g, const RECT& area, float scale);
// True when the click landed on the display (softkeys, TUNER, EQ)
bool DisplayClick(POINT pt, const RECT& area);
// Test hook: 0 = HOME, 1 = DEVICE
void DisplaySetPageForTest(int page);

// EQ handle dragging (the window keeps the mouse captured meanwhile) and the
// wheel, which sets the width (Q) of the selected peak band
bool DisplayDragging();
void DisplayDrag(POINT pt, const RECT& area);
void DisplayEndDrag();
bool DisplayWheel(POINT pt, const RECT& area, int wheelDelta);
