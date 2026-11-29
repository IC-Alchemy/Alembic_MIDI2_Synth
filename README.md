# Alembic

A polyphonic modular synth for Windows, played over MIDI 2.0. Each [rpDSP](https://github.com/IC-Alchemy/rpdsp) block is a module you can patch, 70 in all.

- Per-note MIDI 2.0. Pitch bend, pressure, timbre and per-note controllers go straight to their voice. MIDI 1.0 and MPE are up-converted to the same model.
- MIDI-CI in both directions. Another device can read and edit your patch, and Alembic can edit the devices it finds.
- 29 tunings from Pico2Seq, kept in sync with a Launchpad Pro running our [MIDI 2.0 firmware](https://github.com/IC-Alchemy/launchpad-pro-MIDI2).
- No hidden routing. MIDI only reaches a voice through a cable you can see. New modules arrive with pitch, gate and velocity already patched.

## Status

Tested on Linux and MinGW cross-builds: unit tests, sanitizers, MIDI-CI with MIDI2Sound and the Launchpad firmware, and offline renders of every preset.

Not yet tested on real Windows: the GUI, WASAPI, the native MIDI backends and MIDI-CI with physical hardware. Treat those as unproven.

## Build

rpDSP is a pinned submodule (rpDSPx86, our Windows x64 build of rpDSP).

    git clone --recurse-submodules https://github.com/IC-Alchemy/Alembic_MIDI2_Synth.git

**Windows, Visual Studio 2022:**

    cmake -B build -G "Visual Studio 17 2022" -A x64
    cmake --build build --config Release
    build\Release\Alembic.exe

With the Windows MIDI Services SDK Runtime installed you get native UMP. Without it you get a WinMM-only build. Set `ALEMBIC_MIDI2_SDK_DIR` if the runtime is somewhere other than the default.

**Cross-compile from Linux (MinGW-w64):**

    cmake -B build-win -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake
    cmake --build build-win

**Core, tests and renderer on Linux or macOS:**

    scripts/build-linux.sh          # release build and tests; --help for options
    build/alembic-render --preset "Glass Formants" -o glass.wav

`alembic-render` turns any preset into a WAV offline. `--channels`, `--notes`, `--pressure`, `--hold` and `--tail` shape the render, and `--modules` prints every module with the rpDSP code inside it. Sanitizer and interop notes are in [tests/README.md](tests/README.md).

## Playing it

| View | Key | What's there |
|---|---|---|
| Play | F2 | Transport, sound controls, expression (F3), modulation (F4), effects (F5) |
| Intonation | F6 | Tuning, tonic, A4 from 415 to 466 Hz, scales, Launchpad link |
| Launchpad | F7 | Scale and pad settings for the Launchpad firmware |
| MIDI-CI | F8 | Responder state, discovered devices, message log |
| Patch | F9 | Modules and cables |

- **Patching:** click a module in the sidebar and it lands pre-wired. Drag from an output to an input. Right-click a cable to delete it. Audio runs left to right, control top to bottom.
- **Modulation:** a purple ring on a knob shows its modulation. Right-click a knob to add or remove a source.
- **On-screen keys:** click height sets velocity, vertical drag is pressure, sideways drag bends. `A W S E D F T G Y H U J K` plays an octave, `Z` and `X` shift it.
- **Presets:** pick from the dropdown or send Program Change. Ctrl+S saves to `%APPDATA%\Alembic\Presets`.
- **Files and recording:** Ctrl+O opens `.mid`, `.midi` or `.midi2`. Ctrl+R records a take to `%APPDATA%\Alembic\Recordings`.

On the Launchpad page, set aftertouch to instant, then try presets 091 to 098. Start with a light chord and lean into one pad at a time. In Antenna Choir, Copper Rain and Paper Satellites, the hardest-held pad also raises the delay feedback and wet level.

`Alembic.exe --no-audio --no-midi` runs the editor on its own. `--screenshot ui.png` renders the UI to a file. `ALEMBIC_FORCE_WINMM=1` skips Windows MIDI Services.

## More detail

- [docs/design.md](docs/design.md): the layers and why they're split that way.
- [docs/midi-ci.md](docs/midi-ci.md): Profiles, Property Exchange resources, Network MIDI 2.0 and relative controllers.

Source layout: engine, patch compiler and modules in `src/core`, MIDI-CI in `src/ci`, instrument and presets in `src/host`, the Windows app in `src/win`, the renderer in `src/cli`. Everything except `src/win` builds on Linux.

31 of rpDSP's 35 headers are in use. The other four drive Pico hardware.

## Credits

- **Ladder filter:** the Huovilainen "New Moog" model (Välimäki and Huovilainen, *Computer Music Journal* 30(2), 2006), ported from Richard van Hoesel's Teensy Audio filter with changes by Infrasonic Audio and us. MIT, license in `ladder.h`.
- **MIDI-CI messages:** `src/ci/third_party/microsoft/MidiCiMessage.h` and `src/win/midi2_initializer.hpp` come from Microsoft's [Windows MIDI Services](https://github.com/microsoft/MIDI), MIT.
- **Tunings and scales:** `src/third_party/pico2seq`, our Pico2Seq tuning library, MIT.
- **Launchpad Pro** is a Novation device. Our firmware for it is independent and built on Novation's BSD-licensed open firmware. Neither Alembic nor the firmware is made or endorsed by Novation.

## License

GPL v3.0, the same as rpDSP. See `LICENSE`. The third-party files above keep their own compatible licenses.
