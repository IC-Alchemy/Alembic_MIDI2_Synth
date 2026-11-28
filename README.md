# Alembic

A polyphonic modular synthesizer for Windows and Linux.  A work in progress, but fully functional now.  Every [rpDSP](https://github.com/IC-Alchemy/rpDSPx86) block is a module you can patch, played over MIDI 2.0 and configurable over MIDI-CI and also MIDI back compatible.  

Written for use with [Launchpad MIDI2](https://github.com/IC-Alchemy/launchpad-pro-MIDI2) but works without any MIDI controller, or any MIDI 
Alembic is a polyphonic modular synth for Windows. Each [rpDSP](https://github.com/IC-Alchemy/rpDSPx86) block is a module you can patch. You play it over MIDI 2.0 and configure it over MIDI-CI. The name is the old distillation still; the UI is dark glass with copper trim.

- Per-note MIDI 2.0: pitch bend, pressure, timbre and registered per-note controllers go straight to their voice. MIDI 1.0 and MPE get up-converted to the same model.
- MIDI-CI responder: Discovery, three Profiles (MPE, macro knobs, clock follow) and Property Exchange for the module list, the patch and every parameter. Another initiator can rebuild or edit your patch remotely.
- Microtonal: Pico2Seq's 29 tunings and their scales, kept in sync with a linked Launchpad both ways.
- No hidden connections, and all knobs are single function.  Even MIDI only reaches a voice through a cable or route you can see. New modules arrive with pitch, gate and velocity patched, and you can pull any of it.

## Building

rpDSP comes in as a pinned submodule, [rpDSPx86](https://github.com/IC-Alchemy/rpDSPx86): our Windows x64 build of [rpDSP](https://github.com/IC-Alchemy/rpdsp), same headers, float reverb and delay storage.

    git clone --recurse-submodules https://github.com/IC-Alchemy/Amblemic_MIDI2_Synth.git
    # or, in an existing clone
    git submodule update --init

### Windows (Visual Studio 2022, recommended)

    cmake -B build -G "Visual Studio 17 2022" -A x64
    cmake --build build --config Release
    build\Release\Alembic.exe

With the Windows MIDI Services Desktop App SDK Runtime installed (default `C:\Program Files\Windows MIDI Services\Desktop App SDK Runtime`), you get native UMP. Without it, a WinMM-only build, and CMake tells you. `ALEMBIC_MIDI2_SDK_DIR` points it elsewhere.

### Cross-compiling from Linux (MinGW-w64)

    cmake -B build-win -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake
    cmake --build build-win

Static, WinMM-only `Alembic.exe`, `alembic-tests.exe` and `alembic-render.exe`.

### Core, renderer and tests on Linux or macOS

On Linux, one script does all of it, fetching rpDSP if the submodule is missing:

    scripts/build-linux.sh            # Release build, then the tests
    scripts/build-linux.sh --help     # --debug, --asan, --tsan, --win (MinGW), --native, --clean...

Or by hand:

    cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build && ctest --test-dir build
    build/alembic-render --preset "Glass Formants" -o glass.wav
    build/alembic-render --preset "Full Band" --channels 1-8 --summary
    build/alembic-render --preset "Antenna Choir" --pressure 0.8 --hold 3 --tail 8 -o choir.wav
    build/alembic-render --preset "Antimatter Jaw" --notes 36 --velocity 0.65 --pressure 0.5 --hold 2 --tail 0.5 -o jaw.wav

The renderer plays MIDI channel 1 by default. Use `--channels` with a single channel,
a comma-separated list, or a range from 1 to 16 to audition a preset's parts.
Pass `--pressure 0..1` to send polyphonic aftertouch with each rendered note.

## Status

Tested on Linux and and Windows 11


## Credits and third-party code

- **Ladder filter.** rpDSP's `LadderFilter` (the `filt.ladder` module) is the Huovilainen "New Moog" model, after Vesa Välimäki and Antti Huovilainen, "Oscillator and Filter Algorithms for Virtual Analog Synthesis", *Computer Music Journal* 30(2), 2006. The code is ported from Richard van Hoesel's ladder filter for the Teensy Audio Library, with changes by Infrasonic Audio and IC Alchemy, under the MIT license kept in its header (`external/rpdsp/src/rpdsp/ladder.h`).
- **MIDI-CI messages.** `src/ci/third_party/microsoft/MidiCiMessage.h` and `src/win/midi2_initializer.hpp` come from Microsoft's [Windows MIDI Services](https://github.com/microsoft/MIDI), MIT license.
- **Tunings and scales.** `src/third_party/pico2seq` is IC Alchemy's Pico2Seq tuning library, MIT license.
- **Launchpad Pro.** The Launchpad Pro is a Novation device. The Launchpad Pro MIDI 2.0 firmware that Alembic talks to is independent firmware from IC Alchemy, built on the open Launchpad Pro firmware Novation released under a BSD license. Neither Alembic nor the firmware is made or endorsed by Novation.

## License

Alembic is free software under the GNU General Public License v3.0 (see `LICENSE`), the same license as rpDSP. The third-party files listed above keep their own licenses, which are compatible with it.
