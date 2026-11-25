# Alembic design notes

## Where it comes from

MIDI2Sound is a fixed-architecture MIDI 2.0 test synth: an 8-voice engine with
three oscillators, a ladder filter and two envelopes per voice, a parameter
store, a MIDI-CI agent that is mostly an initiator (it inspects other devices),
and a panel-per-feature Direct2D UI. Alembic borrows its platform layer almost
as is:

| Taken from MIDI2Sound | In Alembic |
|---|---|
| WASAPI shared-mode, event-driven, MMCSS | `src/win/audio_out.*` |
| Windows MIDI Services through C++/WinRT generated at configure time, WinMM fallback up-converted to UMP, a dedicated MTA thread | `src/win/midi_*`, `mta_thread.h`, `midi2_initializer.hpp`, `CMakeLists.txt` |
| Microsoft's vendored `MidiCiMessage.h` and the SysEx7 packetiser | `src/ci` |
| Custom-drawn Direct2D/DirectWrite UI with a screenshot hook for verification | `src/win/gfx.*`, `ui.*` |
| Lock-free queues between MIDI, control and audio threads | `src/core/queue.h` |

and turns the other way on what sits above it:

| MIDI2Sound | Alembic |
|---|---|
| One voice architecture, chosen at compile time | A patch graph, edited live; 68 module types |
| A handful of rpDSP classes | 31 of rpDSP's 35 headers, every algorithm in a module |
| Parameters are fields in a store | Parameters belong to module instances; any output can modulate any parameter |
| MIDI-CI initiator for testing other gear | MIDI-CI responder that exposes the instrument: profiles, patch, catalogue and parameters over Property Exchange |
| Panels per feature | One canvas plus an inspector |

## Layers

```
src/core   engine, patch, module registry, rpDSP module wrappers   (portable)
src/ci     MIDI-CI responder over SysEx7                            (portable)
src/host   Instrument: engine + presets + CI + profiles             (portable)
src/win    WASAPI, MIDI backends, window, UI                        (Windows)
src/cli    alembic-render: offline renderer and module table        (portable)
```

Everything except `src/win` builds and runs on Linux, which is where the tests,
sanitizers and interop test run.

## Threads

| Thread | Calls | Never |
|---|---|---|
| Audio (WASAPI callback) | `Engine::process` | allocates, locks, or touches the patch |
| MIDI callbacks | `Instrument::receiveUmp`, `receiveSysEx` (both only push to queues) | sends MIDI |
| Control (the window's thread) | `Instrument::tick` every frame: drains the CI inbox, answers, sends notifies; all patch edits and `commit` | blocks on audio |

`Engine::sendUmp` and `Engine::command` are lock-free and safe from any thread.
The engine reports back (program changes from MIDI, readouts, the CPU meter)
through atomics and a lock-free event queue.

## Patches and plans

A `Patch` is plain data: modules (id, type, position, parameters, rate
override), cables (from module/output to module/input), mod routes (source
output, target parameter, depth), macros and performance settings. It is the
same JSON that presets, `X-Patch` and the `.alembic.json` files use.

`Engine::commit` compiles the patch into a `Plan` on the control thread:

1. Each module gets an `Instance` (its rpDSP objects and output buffers). An
   instance is reused if the previous plan had one with the same id, type, rate
   and lane count, so patching a cable never resets a reverb tail or a sequencer.
2. Nodes are ordered by dependency. A cable that would close a loop reads the
   previous block's output (a one-block, 32-sample delay), so feedback patches
   are allowed.
3. Unconnected inputs get their *normal*: V/oct inputs read the voice's pitch,
   gate inputs the voice's gate, and so on, so a two-module patch plays.

The plan is handed over with one atomic pointer; the audio thread adopts it at
the top of the next block and publishes the serial it is running, and the
control thread frees older plans once the audio thread has moved past them.

## Voices

Voice-rate modules run once per lane, up to 16 lanes; global modules run once.
`Note In` gives each lane its pitch (V/oct, 0 = C4), gate, velocity, per-note
pressure, timbre, a per-note controller, a per-note random value and release
velocity. MIDI 2.0 per-note pitch bend and
registered per-note controllers land on the lane that holds the note; MIDI 1.0
is up-converted, and in MPE mode member channels act as per-note channels.

Voice modes: Poly (a free lane first, then the oldest released one, then the oldest held note), Mono and Legato
(note stack, glide), Drone (one lane always gated).

## Modulation and performance

- Mod routes add `depth x mean(source block)` to a parameter after smoothing;
  the inspector shows the modulated value live.
- 16 macro knobs drive parameters through `rpdsp::KnobBank<2, 8>`: two pages of
  eight, with pickup so a hardware knob doesn't jump a value.
- MIDI clock (with the Clock profile on) drives `rpdsp::transport`, which
  sequencers and clock dividers read; otherwise an internal tempo runs.

## MIDI-CI

`CiResponder` is transport-agnostic: bytes in (`receive`), bytes out through a
callback, with a per-source MUID table. `Instrument` owns the device-specific
parts: the three profiles and what they switch, and the Property Exchange
resources, which are computed from the live patch at request time.
Subscriptions are tracked per peer; `X-Patch` sends full updates when the patch
changes, `X-ParamValues` sends partial updates for the parameters that moved.
Replies are chunked to the peer's receivable size.

## Decisions worth knowing

- **C++17 core, C++20 only for MSVC** (C++/WinRT needs coroutines). The core
  has been built and tested both ways.
- **No exceptions across the audio thread**, no allocation in `process`.
- **`dark_reverb.h` and `<windows.h>` stay apart**: the reverb uses identifiers
  that Windows headers define as macros (`near`, `far`), so only
  `modules_fx.cpp` includes it and nothing in that file includes Windows
  headers.
- **The window renders offline when there's no audio device**, so the editor,
  meters and readouts still work (and screenshots show a running patch).
