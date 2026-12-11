#pragma once
#include <windows.h>
#include "wasapi_engine.h"

class MidiEngine;

// Gives the window its MIDI panel. Call before ShowMixerWindow.
void SetMixerMidiEngine(MidiEngine* midi);

// Opens the 6-channel analog mixer & cable patchbay window.
void ShowMixerWindow(HWND parent, WasapiEngine* engine);

// Loads the last saved routes file once per process (no-op afterwards).
// Returns true only when a patch file was actually loaded.
bool LoadLastPatchIfAny(WasapiEngine* engine);
