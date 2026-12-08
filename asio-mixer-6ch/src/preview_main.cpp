#include <windows.h>
#include "wasapi_engine.h"
#include "mixer_gui.h"

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
    WasapiEngine engine;
    engine.Start(48000, 256);
    ShowMixerWindow(nullptr, &engine);
    engine.Stop();
    return 0;
}
