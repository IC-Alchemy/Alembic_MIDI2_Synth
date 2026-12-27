# Alembic

[![CI](https://github.com/IC-Alchemy/Alembic_MIDI2_Synth/actions/workflows/ci.yml/badge.svg)](https://github.com/IC-Alchemy/Alembic_MIDI2_Synth/actions/workflows/ci.yml)
[![License: GPL v3](https://img.shields.io/badge/license-GPL--3.0-blue)](LICENSE)

A polyphonic modular synth for Windows, played over MIDI 2.0. Each [rpDSPx86](https://github.com/IC-Alchemy/rpDSPx86) block is a module you can patch, 72 in all.

- Per-note MIDI 2.0. Pitch bend, pressure, timbre and per-note controllers go straight to their voice. MIDI 1.0 and MPE are up-converted to the same model.
- MIDI-CI in both directions. Another device can read and edit your patch, and Alembic can edit the devices it finds.
- 29 tunings from Pico2Seq, kept in sync with a Launchpad Pro running our [MIDI 2.0 firmware](https://github.com/IC-Alchemy/launchpad-pro-MIDI2).
- No hidden routing. MIDI only reaches a voice through a cable you can see. New modules arrive with pitch, gate and velocity already patched.

## Screenshots

![The Play page with the Northern Arc preset](docs/screenshots/play.png)

**Play** (F2): modulation sources on the left, the sound and effect modules in the middle, and the output mixer on the right.

| | |
|---|---|
| ![The Sequencer page running Polymeter Acid](docs/screenshots/sequencer.png) | ![The Patch page with the Copper Ladder preset](docs/screenshots/patch.png) |
| **Sequencer** (F4): Polymeter Acid, with each lane looping on its own length. | **Patch** (F9): Copper Ladder's modules and cables. |
| ![The Presets page](docs/screenshots/presets.png) | ![The Intonation page](docs/screenshots/intonation.png) |
| **Presets** (F11): the grouped catalog, a preview of the sound and each part's MIDI routing. | **Intonation** (F6): tunings, tonic, A4 reference and scales. |
| ![The Monitor page with a chord held](docs/screenshots/monitor.png) | |
| **Monitor** (F3): decoded MIDI 2.0 packets, live voices and the output scope. | |

## Status

Alembic has been extensively tested on Windows with physical MIDI hardware. The GUI, WASAPI audio, native Windows MIDI Services, and the full MIDI 2.0 feature set are working, including per-note expression and MIDI-CI.

All application and Launchpad settings work on Windows. Alembic communicates in both directions with a Launchpad Pro running our MIDI 2.0 firmware, including reading and changing its tuning, scale, split, and pad settings.

Linux and MinGW cross-build testing also covered unit tests, sanitizers, MIDI-CI with MIDI2Sound and the Launchpad firmware, and offline renders of every preset.

## Download

Download the latest Windows build from the [Releases](https://github.com/IC-Alchemy/Alembic_MIDI2_Synth/releases) page: the zip, or the standalone `Alembic.exe` on its own. The release builds are WinMM-only; build it yourself for native Windows MIDI Services.

## Build

Alembic uses [rpDSPx86](https://github.com/IC-Alchemy/rpDSPx86), our Windows x64 build of [rpDSP](https://github.com/IC-Alchemy/rpdsp), as a pinned submodule at `external/rpDSPx86`. It exports the CMake target `rpdspx86::rpdspx86`, uses the `rpdspx86` C++ namespace, and provides headers under `rpdspx86/`.

    git clone --recurse-submodules https://github.com/IC-Alchemy/Alembic_MIDI2_Synth.git

For an existing checkout, run `git submodule update --init external/rpDSPx86`. To use a different rpDSPx86 checkout, set `-DALEMBIC_RPDSP_DIR=/path/to/rpDSPx86` or pass `--rpdsp /path/to/rpDSPx86` to `scripts/build-linux.sh`.

**Windows, Visual Studio 2022:**

    cmake -B build -G "Visual Studio 17 2022" -A x64
    cmake --build build --config Release
    build\Release\Alembic.exe

With the Windows MIDI Services SDK Runtime installed you get native UMP. Without it you get a WinMM-only build. Set `ALEMBIC_MIDI2_SDK_DIR` if the runtime is somewhere other than the default.

**CPU tuning.** rpDSPx86's `RPDSPX86_CPU` profile applies to Alembic's core, app, renderer and tests. CMake prints the selected profile (`Alembic: rpDSPx86 CPU profile ...`).

- The build scripts default to `portable`, so their binaries run on any x86-64 CPU.
- `scripts\build-alembic.ps1 -Zen3` (clang-cl) and `scripts/build-linux.sh --znver3` (Clang or GCC) tune for AMD Zen 3; those binaries may not start on other CPUs.
- A fresh native `cmake` build defaults to `avx2` with a supported x86-64 compiler and host AVX2 and FMA. Cross builds default to `portable`. Use `-DRPDSPX86_CPU=portable` for binaries you plan to distribute.
- Older Alembic builds used `RPDSP_CPU`. CMake accepts it for migration only when `RPDSPX86_CPU` is not already set; update any build commands to use the new name.

**Cross-compile from Linux (MinGW-w64):**

    cmake -B build-win -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake
    cmake --build build-win

**Core, tests and renderer on Linux or macOS:**

    scripts/build-linux.sh          # release build; --help for options
    build/alembic-render --preset "Funk Clav" -o clav.wav

`alembic-render` turns any preset into a WAV offline. `--channels`, `--notes`, `--pressure`, `--hold` and `--tail` shape the render, and `--modules` prints every module with the rpDSPx86 code inside it. Sanitizer and interop notes are in [tests/README.md](tests/README.md).
<img width="1600" height="960" alt="image" src="https://github.com/user-attachments/assets/e9f8e590-8ac0-4d52-908f-5ef43accdf1f" />
## Playing it

| View | Key | What's there |
|---|---|---|
| Play | F2 | Expression and modulation sources, sound, effects and the output mixer |
| Sequencer | F4 | Each part's polymetric step sequencer and arpeggiator |
| Presets | F11 | Grouped catalog, sound and voice previews, per-part MIDI routing |
| Intonation | F6 | Tuning, tonic, A4 from 415 to 466 Hz, scales, Launchpad link |
| Launchpad | F7 | Scale, split and pad settings for the Launchpad firmware; both halves when split |
| MIDI-CI | F8 | Responder state, discovered devices, message log |
| Monitor | F3 | Every incoming MIDI 1.0 / 2.0 packet decoded and filterable, plus live voices, controllers and the output scope. REC logs every packet to CSV in `%APPDATA%\Alembic\Logs`; EXPORT saves what the list shows |
| Patch | F9 | Modules and cables |
| Clip Player | F10 | Play, seek, record and save MIDI files |

- **Patching:** click a module in the sidebar and it lands pre-wired. Drag from an output to an input. Right-click a cable to delete it. Audio runs left to right, control top to bottom.
- **Expression Routing** on Play shows the selected input's recent level and its destinations. Click Velocity, Aftertouch or another source, then click knobs or channel faders to assign it to several controls. Drag on a knob to set depth as you assign. Press Esc or click **Done** to finish. Hover a source or knob to trace its connections.
- **Per-note MIDI 2.0** in the same list holds Note bend and every per-note controller your keyboard has sent. Use **+ Add controller…** to list one by number. Nothing changes until you assign it.
- **Scale and invert** each destination by dragging its graph vertically. Hold Shift for fine changes, drag through zero to invert, or double-click to reset. The dot tracks the live input across the graph. **Out** shows the signed contribution of that route. When a utility processes the input first, the destination graph uses the utility's output. Click a destination name to reveal its knob when available.
- **Output mixer** shows one strip per stereo feed. Each strip has pan, mute, a vertical level fader, and L/R meters. A red clip light holds briefly after a peak reaches 0 dBFS. Click its row to clear it. Master at the right controls the summed audio and keeps its setting when you load a preset.
- **On-screen keys:** click height sets velocity, vertical drag is pressure, sideways drag bends. `A W S E D F T G Y H U J K` plays an octave, `Z` and `X` shift it.
- **Presets** previews the modules, voices and MIDI inputs in each sound. Load a preset to edit each part's device and channel. Select **All MIDI inputs** in the top bar to play from multiple devices. Ctrl+S saves those routes with the patch in `%APPDATA%\Alembic\Presets`. MIDI-CI can read or set the complete patch through `X-Patch` and change channels through `X-ParamValues`.
- **Sequencer** gives each part Pico2Seq's polymetric step sequencer. Gate, Note, Velocity, Octave, Filter and Mod A-D are lanes, and each loops on its own length, start and divide: give the Filter lane 7 steps against a 16-step melody and the tone shifts on every pass. Notes are scale degrees of the intonation's scale. **Keys** decides what the part's keys do: Play them as usual, Transpose the sequence, or Trigger it from its first step while a key is held. **Arpeggiator** mode takes the keys instead and plays them Up, Down, Converge, Thumb Up and the other Pico2Seq patterns across 1-4 octaves, on a Euclidean rhythm with accent, chance and ratchets; the Velocity, Octave, Filter and Mod lanes keep stepping under it. The Filter lane and Mod A-D reach the sound through the Step Lanes module: **Route Filter lane to filters** wires the filter, and Mod A-D show up under Sources on the Play page. Try presets 34 to 36.
- **Clip Player** opens `.mid`, `.midi` or `.midi2` with Ctrl+O. Press Space to play or pause and drag to seek. Ctrl+R starts or stops a recording in `%APPDATA%\Alembic\Recordings`. Saving as `.mid` drops per-note bend and per-note controllers.

The default list holds 58 presets. Every one sets a key and the Launchpad's play settings, and with **Link to Launchpad** on, loading it sends both to the Launchpad. Turning the link on sends them again. Aftertouch smoothing and response are always heavy, and factory presets set Note In’s **Pressure curve** to Firm, so full aftertouch takes a hard press. Most presets rotate through Mixolydian, Dorian and Lydian Dominant. Moog Baroque uses the chromatic scale.

- **001 to 024, Dual** — Channel 1 plays a pressure pad with reverb and echo. Channel 2 plays a velocity-sensitive lead through a Moog ladder. Programs 001–004 use one oscillator, 005–008 add a second, and 009–012 use three. Programs 013–016 add pulse-width modulation, 017–020 add fixed hard sync, and 021–024 add stereo echo. Oscillator pitch stays fixed relative to the played note. Aftertouch opens the lead filter. The upper half uses Two-stage velocity and the Hard curve. Firmware without per-side settings gets only the members it lists.
- **025 to 027, Mono Leads** — Each lead uses three band-limited oscillators, a Moog ladder and glide.
- **028 to 030, Keys & Poly** — Felt Keys, Struck Tines and Three Drawbars use short reverb.
- **031 to 033, Pressure Pads and Pads** — Opal Strata responds to pressure on each note. Hyper Stack and Prism Pad follow.
- **034 to 036, Sequencer** — These patches start with the part's step sequencer or arpeggiator running.
- **037 to 038, Bare Bones** — Try a pad and lead split with one sine oscillator per side, then one with three oscillators per side and filter sweeps.
- **039 to 042, Moog Baroque** — Brandenburg Oboe, Air Cello, Two-Manual Harpsichord and Principal Plenum.
- **043 to 058, DSP Recipes** — These 16 patches explore band-limited oscillators, lower DSF sidebands, formant shifts and other rpDSPx86 recipes.

Factory presets use Dark Reverb's eight-line FDN voicing and an ADSR with a routed **Slope** control. Positive slope moves faster near the start of each segment; negative slope moves faster near the end. Time settings stay independent of slope. Echoes vary between clean stereo, tape and bucket-brigade delay.

The older factory presets are archived, not deleted. **Show archived** on the Presets page lists them after the default ones, and the setting is saved.

`Alembic.exe --no-audio --no-midi` runs the editor on its own. `--screenshot ui.png --page presets` captures the Presets page. `ALEMBIC_FORCE_WINMM=1` skips Windows MIDI Services.

## More detail

- [docs/design.md](docs/design.md): the layers and why they're split that way.
- [docs/midi-ci.md](docs/midi-ci.md): Profiles, Property Exchange resources, Network MIDI 2.0 and relative controllers.

Source layout: engine, patch compiler and modules in `src/core`, MIDI-CI in `src/ci`, instrument and presets in `src/host`, the Windows app in `src/win`, the renderer in `src/cli`. Everything except `src/win` builds on Linux.

Run `alembic-render --modules` for the current module inventory and the rpDSPx86 algorithms each module wraps.

## Credits

- **Ladder filter:** the Huovilainen "New Moog" model (Välimäki and Huovilainen, *Computer Music Journal* 30(2), 2006), ported from Richard van Hoesel's Teensy Audio filter with changes by Infrasonic Audio and us. MIT, license in `ladder.h`.
- **MIDI-CI messages:** `src/ci/third_party/microsoft/MidiCiMessage.h` and `src/win/midi2_initializer.hpp` come from Microsoft's [Windows MIDI Services](https://github.com/microsoft/MIDI), MIT.
- **Tunings and scales:** `src/third_party/pico2seq`, our Pico2Seq tuning library, MIT.
- **Launchpad Pro** is a Novation device. Our firmware for it is independent and built on Novation's BSD-licensed open firmware. Neither Alembic nor the firmware is made or endorsed by Novation.

## Contributing

Reports from real Windows machines with real MIDI hardware help most. Use the [issue forms](https://github.com/IC-Alchemy/Alembic_MIDI2_Synth/issues/new/choose), and take questions and patches you want to share to [Discussions](https://github.com/IC-Alchemy/Alembic_MIDI2_Synth/discussions). [CONTRIBUTING.md](CONTRIBUTING.md) covers building, testing and pull requests, [CHANGELOG.md](CHANGELOG.md) lists what changed, and security problems go through [SECURITY.md](SECURITY.md).

## License

GPL v3.0, the same as rpDSPx86. See `LICENSE`. The third-party files above keep their own compatible licenses, listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
