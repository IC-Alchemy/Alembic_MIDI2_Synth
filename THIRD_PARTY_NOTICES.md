# Third-party notices

Alembic includes code from these projects. Each keeps its own license, and
each license is compatible with Alembic's GPL v3.0. Binary releases include
this file so the notices travel with the program.

| Component | Where | License | Source |
|---|---|---|---|
| rpDSP (rpDSPx86) | `external/rpdsp` (submodule) | GPL v3.0 (the pinned commit's own README still says MIT, which is also compatible) | [IC-Alchemy/rpDSPx86](https://github.com/IC-Alchemy/rpDSPx86) |
| Huovilainen ladder filter, via the Teensy Audio Library port by Richard van Hoesel, with changes by Infrasonic Audio | `ladder.h` in rpDSP | MIT, license text in the file | [PaulStoffregen/Audio](https://github.com/PaulStoffregen/Audio) |
| Windows MIDI Services MIDI-CI message code | `src/ci/third_party/microsoft/` | MIT, Copyright (c) Microsoft Corporation | [microsoft/MIDI](https://github.com/microsoft/MIDI) |
| Windows MIDI Services SDK initializer, adapted | `src/win/midi2_initializer.hpp` | MIT, Copyright (c) Microsoft Corporation | [microsoft/MIDI](https://github.com/microsoft/MIDI) |
| Pico2Seq tuning and scale library | `src/third_party/pico2seq/` | MIT, Copyright (c) IC Alchemy, see its `LICENSE` | Pico2Seq |

The ladder filter model is described in Välimäki and Huovilainen, "Oscillator
and Filter Algorithms for Virtual Analog Synthesis", *Computer Music Journal*
30(2), 2006.

## Trademarks

Novation and Launchpad are trademarks of Focusrite Audio Engineering Ltd.
Alembic is an independent project, not made or endorsed by Novation.
