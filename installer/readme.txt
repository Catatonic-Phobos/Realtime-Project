Patchb@y (Realtime Project) 1.7.0
=================================

REALTIMEProject: AUDIO and MIDI in one window
---------------------------------------------
- Header buttons AUDIO and MIDI show or hide each panel.
- MIDI: up to 64 IN and 64 OUT, 3 shown per side (scroll bar or mouse wheel
  for the rest). RTP-MIDI sessions on UDP 5004 and 5006 (e.g. rtpmidid) or
  local MIDI ports. Click the jack of a strip to pick the strip to connect.
- loopMIDI provides the virtual ports your DAW listens to. Create them in the
  loopMIDI window, then pick them in the MIDI OUT strips.
- Each MIDI IN lists the OUTs it feeds, and each OUT lists the INs it
  receives (the same route seen from both sides). Click the name to remove
  it. Click MIDI ALL to switch a route to a channel list, then + / - to choose
  which of the 16 channels it passes. Clock, start/stop and SysEx always pass.
- The MIDI patch is saved automatically.
- Audio runs in WASAPI Exclusive (16-bit when the interface accepts it). The
  MASTER button shows how many streams got it. Enable "Allow applications to
  take exclusive control" for each interface in Windows Sound > Properties >
  Advanced; a device that refuses it keeps working in shared mode.
  VB-Audio virtual cables and the output the RETURN listens to always run
  in shared mode, so Windows programs can play into them.
- The display between the MIDI groups: HOME, and DEVICE for the strip you
  click (meters, TUNER for each side, EQ). Needs the MIDI panel visible.
- EQ: 8 fixed bands (33, 66, 333, 666, 1111, 3333, 6666, 11111 Hz) per strip,
  on the monitoring path only (IN to its OUTs, OUT before its fader and the
  Master); the signal sent to the DAW stays clean. Saved in the .patchbay file.
- VIBE (display page): on an IN strip, a noise gate with no added latency.
  Old/IS/KOOl (Vintage Studio) -60 dB, H1-SocietY (Hi-Tech Studio) -38 dB. It is
  a smooth downward expander on the monitoring path and the strip meter; the
  signal sent to the DAW stays clean. Saved in the .patchbay file.
  On an OUT strip it is a compressor / limiter with three knobs (drag or use the
  wheel): RATIO 1.5:1 to 20:1 and AUTO (limiter), THRESH 0 dB (off) to -30 dB,
  MAKEUP AUTO or -12 to +12 dB. AUTO is "constant gain" as in ReaLimit: the
  make-up follows the threshold, so a full-scale input leaves at full scale and
  the maximum volume does not change. It runs before the strip EQ and the fader,
  with no look-ahead (no latency), so a very fast peak can pass the ceiling for
  a fraction of a millisecond; the output stage clamps at full scale.
- OUT strips have a padlock between M-L and M-R: locked, the two faders move
  together and keep their distance.
- VB-Audio virtual cables are offered only on the RETURN strip.
- The level meters of the strips are in dB, on the same scale printed on them.
- Replaces the standalone MIDIb@y.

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
- ASIO driver registered: "Patchb@y".

How to use it in Reaper
-----------------------
1. Options > Preferences > Audio > Device > ASIO > "Patchb@y".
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
Control Panel > Programs > "Patchb@y" or Uninstall.exe in the
installation folder. The uninstaller stops the service, unregisters the ASIO
driver and removes the auto-start entry.
