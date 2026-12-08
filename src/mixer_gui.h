#pragma once
#include <windows.h>
#include "wasapi_engine.h"

// Opens the 6-channel analog mixer & cable patchbay window.
void ShowMixerWindow(HWND parent, WasapiEngine* engine);

// Loads the last saved routes file once per process (no-op afterwards).
void LoadLastPatchIfAny(WasapiEngine* engine);
