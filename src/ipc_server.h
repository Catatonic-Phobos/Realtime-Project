#pragma once
class WasapiEngine;

// Runs in PatchbayTray.exe: accepts the ASIO driver DLL's control-pipe
// connections, maps its shared-memory bridges and pumps audio between the
// engine's internal rings and the bridge.
void StartIpcServer(WasapiEngine* engine);
void StopIpcServer();
