Patchb@y (Realtime Project) 1.3.1
=================================

Requirements / Dependencies
---------------------------
- Windows 10 or 11, 64-bit.
- Visual C++ 2015-2022 Runtime (x64): bundled in this installer and
  installed automatically (skipped if a recent version is already present).
- VB-Cable (virtual audio device by VB-Audio): NOT bundled. The installer
  downloads it from the official site (https://www.vb-audio.com) at install
  time and runs the original package, unmodified. Needs internet; it can be
  skipped (components page) and installed later.

What was installed
------------------
- PatchbayTray.exe  : audio service + patchbay panel (lives in the tray,
                      near the clock). Starts with Windows.
- AsioMixer6Ch.dll  : virtual 6-channel ASIO driver (IN 1-3, OUT 0-3, Return),
                      registered for any DAW (e.g. Reaper).

Pre-configured
--------------
- Default patch at %APPDATA%\Patchbay\default.patchbay (MON enabled on strips,
  monitoring on, DAW muted until you pick your devices).
- Automatic start with Windows (per-user Run key).
- ASIO driver registered: "ASIO Mixer 6Ch (WASAPI)".

How to use it in Reaper
-----------------------
1. Options > Preferences > Audio > Device > ASIO > "ASIO Mixer 6Ch (WASAPI)".
2. On your tracks, pick mono inputs: In 1 L / In 1 R / In 2 L / In 2 R ...
3. For play-along (lowest latency), keep the Patchbay panel buffer at
   128 samples and the IN tracks at 48 samples (the engine already tries).
4. Each strip has a tri-state button: MON (direct monitoring) / DAW (sends to
   Reaper) / MUTE. For mono amp/guitar strips, turn on the MONO button to
   spread L -> R.

VB-Cable
--------
Installed from the official VB-Audio package (not bundled). It creates the
"CABLE Input" (output) and "CABLE Output" (input) devices. Tip: keep
"CABLE Output" as the default Windows recording device to capture app audio.

Uninstall
---------
Control Panel > Programs > "Patchb@y (ASIO Mixer 6Ch)" or Uninstall.exe in the
installation folder. The uninstaller stops the service, unregisters the ASIO
driver and removes the auto-start entry.
