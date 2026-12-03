# Tests

## Unit tests

```
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build && ctest --test-dir build --output-on-failure
```

`alembic-tests` holds 123 tests. The main groups:

| File | Covers |
|---|---|
| `test_modules.cpp` | Registry specs are valid; every module type runs finite with defaults and at parameter extremes; sources sound from their normals alone |
| `test_engine.cpp` | Pitch accuracy, polyphony and stealing, MIDI 2.0 per-note bend, pitch attribute, pressure and timbre, MIDI 1.0 bytes, sustain, mono/legato/drone, MPE, program change, macros and pickup, mod routes, recompiling without dropouts, feedback cycles, MIDI clock, patch JSON round trip |
| `test_ci.cpp` | Discovery, other MUIDs and NAKs, endpoint and invalidate MUID, profiles, Property Exchange capabilities and resources, chunking to the peer's limit, setting parameters and the patch, subscriptions, CI over UMP SysEx7 |
| `test_presets.cpp` | The factory set and its order, each preset loads cleanly, plays a chord and releases; pressure pads; presets merged as parts on their own channels; Rhythm Sequencer masks on the transport grid |
| `test_threads.cpp` | MIDI, control and audio threads running at once (meant for ThreadSanitizer) |

Run one test with `alembic-tests <name-substring>`.

## Sanitizers (GCC or Clang)

```
cmake -B build-asan -G Ninja -DALEMBIC_SANITIZE=address,undefined
cmake --build build-asan && ctest --test-dir build-asan

cmake -B build-tsan -G Ninja -DALEMBIC_SANITIZE=thread
cmake --build build-tsan && ctest --test-dir build-tsan
```

## MIDI-CI interop with MIDI2Sound

Builds MIDI2Sound's own MIDI-CI initiator and points it at Alembic's responder
in memory. Off Windows, the files in `interop/shim` stand in for the few
Windows-only headers it includes.

```
cmake -B build -G Ninja -DALEMBIC_MIDI2SOUND_DIR=/path/to/MIDI2Sound
cmake --build build && ctest --test-dir build -R interop --output-on-failure
```

It checks that MIDI2Sound discovers Alembic (MUID, MIDI-CI version, categories,
max SysEx size), lists its profiles with the right on/off states, and reads
`ResourceList` and `DeviceInfo` with status 200.

## MIDI-CI interop with the Launchpad Pro MIDI 2.0 firmware

Compiles the firmware's own MIDI-CI responder and Property Exchange code
(`src/midici` and the settings and scales it edits) for the host, with
`interop/launchpad_shim.cpp` standing in for the USB and flash layers, and
drives it with Alembic's initiator. Messages cross as SysEx7 UMP into Alembic
and as whole payloads into the firmware, as on the wire.

```
cmake -B build -G Ninja -DALEMBIC_LAUNCHPAD_DIR=/path/to/launchpad-pro-MIDI2
cmake --build build && ctest --test-dir build -R launchpad --output-on-failure
```

It checks Discovery, the resource list and schemas (25 scale names, or 61 with intonation, and ranges),
both subscriptions, a Set of the root and the velocity curve reaching the
firmware's settings, a change on the device arriving through the subscription,
the "instant" pressure threshold where the firmware offers it, and that a value
the firmware refuses (channel 17) is put back on screen.
When the firmware tree has intonation (`src/scales/tuning.c`), it also checks
that the 61 scales and every tuning's name, default and offered scales match
Alembic's, that every note's pitch for every tuning, tonic and four A4 values
agrees with the firmware's MIDI 2.0 pitch attribute (within 1/512 semitone),
and the intonation link: adopting the device's setting on connect, a change
from Alembic reaching the firmware, one from the firmware reaching Alembic,
and turning the link back on pushing Alembic's setting.
`ALEMBIC_SHOW_LOG=1` prints the whole exchange.

## Offline renders

```
build/alembic-render --list                         # factory presets
build/alembic-render --modules                      # the module table in the README
build/alembic-render --preset "Echo Pluck" -o pluck.wav
build/alembic-render --preset 2 --summary           # peak, RMS and CPU, no file
build/alembic-render --patch my.alembic.json --notes 48,60,67 --arp 0.25 -o arp.wav
```
