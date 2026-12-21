# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

LPF TOWER: a C++17/SDL2 audio-visual engine for an installation of three vertically stacked monochrome CRTs. Sound grains fall from the top CRT to the bottom one, and a low-pass filter closes as they sink. `README.md` (Japanese) has the concept, CLI flags and key bindings. `SPEC.md` (Japanese) specifies the planned exhibition redesign: scenes, per-CRT visuals, flash limits.

## Commands

```powershell
# Build (g++ -O2 -Wall -Wextra; also copies SDL2.dll into build\)
powershell -ExecutionPolicy Bypass -File .\build.ps1

# Headless smoke test: the only automated test; opens no window or audio device
.\build\lpf-tower.exe --smoke

# Run: single-window preview / the real installation
.\build\lpf-tower.exe
.\build\lpf-tower.exe --displays 1,2,3 --raw
```

- `build.ps1` hardcodes the toolchain: compiler from `C:\TDM-GCC-64`, SDL2 headers, import library and DLL from `C:\msys64\mingw64`.
- It compiles only `src/main.cpp`; everything else is header-only. A new `.cpp` file must be added to `build.ps1`.
- `--smoke` runs 240 audio blocks and renders, printing `SMOKE_OK peak=... grains=... pressure=... chord=...`. Exit code 2 = non-finite sample, 3 = peak outside (0.001, 1.05]. It does not check the picture or any SDL window code.

## Architecture

`dsp.hpp` (constants, DSP primitives, shared structs) ← `engine.hpp` (`SedimentEngine`) and `renderer.hpp` (`MonochromeCrtRenderer`) ← `main.cpp` (CLI, `DisplayRig` windows, event loop, HUD). The engine and renderer do not know about each other or about SDL.

**The audio callback drives the simulation.** `SedimentEngine::processAudio` runs on the SDL audio thread. Each block it calls `stepPhysics` once (sequencer clock, chord changes, grain motion, sediment), synthesizes the samples, then publishes a snapshot. The render loop never advances the simulation. If no audio device opens, the main loop calls `processAudio` with a dummy buffer once per frame, so simulation speed then depends on frame rate.

**Only two channels cross the threads:**
- UI → audio: the atomics in `EngineParams` (the manual kick is a request counter). `processAudio` clamps the values again.
- Audio → UI: `RenderSnapshot`, copied under a mutex by `publishSnapshot` / `copySnapshot`. New engine state that the renderer needs goes through this struct.

Keep code reached from `processAudio` free of allocation and I/O. Grains live in a fixed pool (`kMaxGrains`); spawns are silently dropped when it is full. Use the engine's `Rng`, not the standard library's. `main` seeds it differently on each launch; `--smoke` uses the fixed default seed.

**One vertical coordinate ties sound to picture.** Grain `y` runs 0..3 across all CRTs, and `floor(y)` is the zone: 0 top/HIGH, 1 mid/LPF, 2 bottom/SUB. `y` sets a grain's pitch drop, FM amount, filter cutoff, delay/reverb send, zone mix and motion physics. The renderer uses the same value for position and hides grains within `kBezelHalf` of y=1 and y=2, the physical gap between tubes. Changing the mapping affects both audio and video.

**The cycle:** grains land and raise `sediment_` → its average becomes `pressure_` → pressure enables extra kicks → a kick releases sediment as rising "vapor" grains → vapor reaching the top respawns as a falling grain. Tuning one constant shifts the whole loop. The sediment surface height is computed separately in `stepPhysics` (`surfaceY`), `triggerBottomKick` (vapor spawn height) and `drawSediment` (`surfY`), so keep those three roughly in step.

**Rendering** is on the CPU, into a 320x240 buffer per zone. Elements add into float phosphor buffers that decay over time. `finalizeZone` then tone-maps to grayscale ARGB and inverts pixels where the grain and waveform masks overlap each other or bright areas. `drawText` writes to the final ARGB buffer, so call it after `render()`. Its 5x7 font is a partial table (no `J`, for example), and missing characters draw as blanks.

**`DisplayRig`** has two modes: one preview window showing all three zones, or three independent windows. Switching modes destroys and recreates the windows. `moveWindowToDisplay` deliberately leaves fullscreen before moving, so that Windows migrates the window reliably.

## CLI details missing from the README

- Flags are parsed in order, and `--displays` and `--display` turn fullscreen on, so `--windowed` must come after them.
- `--fullscreen` / `--fs` starts in fullscreen; the `T` / `Shift+T` keys adjust phosphor trail length.
