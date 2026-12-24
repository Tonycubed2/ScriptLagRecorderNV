# Script and DLL Lag Recorder for Fallout New Vegas

An xNVSE plugin that records which scripts take the frame's time, and which DLL the game's main thread is busy in.

It only reads: it changes nothing in the game's scripts. Port of the Skyrim and Fallout 4 versions.

Nexus Mods: https://www.nexusmods.com/newvegas/mods/101259

## Requirements

- Fallout New Vegas 1.4.0.525 (Steam or GOG)
- xNVSE 6 or later

## In game

- **Pip-Boy > Items > Aid > Lag Recorder** opens the window. It is given once a save is loaded, and it is never used
  up (the plugin hooks Actor::EquipItem, 0x88C650, so using it opens the window instead).
- **Set hotkey** in the window to open it with a key as well; **Clear** removes the key.
- While the window is open the game gets no keys and no mouse. Opened from the Pip-Boy, the game is paused (the
  Pip-Boy pauses it); opened with the hotkey during play, the game keeps running.

## How it works

- Scripts: New Vegas runs its scripts (quest, object and effect scripts) inside the frame through Script::Execute
  (0x5AC1E0). Every run is timed; a script's own time leaves out the scripts it starts.
- DLLs: about 10 times a second the main thread is stopped for a few microseconds, the top of its stack is copied,
  and the return addresses on it are matched to the loaded modules.
- Window: Dear ImGui on Direct3D 9. The game makes its device before xNVSE plugins load, so it is read from the
  game's renderer (NiDX9Renderer at 0x11F4748, device at +0x288) and its Present is hooked. DirectInput's
  GetDeviceState and GetDeviceData hold the keyboard and mouse back while the window is drawn, and give the window its
  mouse and keys (the game keeps the Windows pointer in the middle).
- Log: Documents\My Games\FalloutNV\NVSE\ScriptLagRecorder.log. Reports: the ScriptLagRecorder folder next to it.

## Build

Visual Studio 2022 (Win32): `cmake --preset vs2022-win32`, then `cmake --build build --config Release`.
The plugin ScriptLagRecorder.esp is made by `tools\make_esp.py`.

## Credits

- Dear ImGui by Omar Cornut, MIT License
- xNVSE team (plugin API and game addresses)
- subirs: Russian translation (from the Skyrim version)

## License

GPL-3.0 (see LICENSE). Dear ImGui: MIT.
