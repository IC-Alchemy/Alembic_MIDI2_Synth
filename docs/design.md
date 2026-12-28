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
| A handful of rpDSPx86 classes | Oscillators, filters, modulation, effects and physical models exposed as patchable modules |
| Parameters are fields in a store | Parameters belong to module instances; any output can modulate any parameter |
| MIDI-CI initiator for testing other gear | MIDI-CI responder that exposes the instrument: profiles, patch, catalogue and parameters over Property Exchange |
| Panels per feature | One canvas plus an inspector |

## Layers

```
src/core   engine, patch, module registry, rpDSPx86 module wrappers   (portable)
src/ci     MIDI-CI responder and initiator over SysEx7              (portable)
src/host   Instrument: engine + presets + CI + profiles + devices   (portable)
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
| Windows MIDI Services worker (`mta_thread.h`) | Opens, closes and sends; once a second compares the open inputs with what exists and with the service's process id, and reconnects (`host/midi_link.h`) | touches the engine, except note offs for a lost input (`Instrument::releaseUmp`) |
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

1. Each module gets an `Instance` (its rpDSPx86 objects and output buffers). An
   instance is reused if the previous plan had one with the same id, type, rate
   and lane count, so patching a cable never resets a reverb tail or a sequencer.
2. Nodes are ordered by dependency. A cable that would close a loop reads the
   previous block's output (a one-block, 32-sample delay), so feedback patches
   are allowed.
3. Unconnected inputs read zero (or one, for a few gains). Nothing reaches a
   module from MIDI unless a cable or a route shows it: an input's *normal*
   only names the Note In output it usually wants, so the editor can cable it
   visibly when the module is added (`Patch::wireNoteInputs`). Version 1
   patches, which relied on hidden normals, are cabled explicitly on load.

The plan is handed over with one atomic pointer; the audio thread adopts it at
the top of the next block and publishes the serial it is running, and the
control thread frees older plans once the audio thread has moved past them.

## Voices

Voice-rate modules run once per lane, up to 16 lanes; global modules run once.
`Note In` gives each lane its pitch (V/oct, 0 = C4), gate, velocity, per-note
pressure, timbre, a per-note controller, a per-note random value and release
velocity. `Last Note` gives global modules the newest note's pitch, an
any-key gate, its velocity and the strongest pressure. MIDI 2.0 per-note pitch bend and
registered per-note controllers land on the lane that holds the note; MIDI 1.0
is up-converted, and in MPE mode member channels act as per-note channels.

Each lane also keeps every registered and assignable per-note controller its
note received (`core/per_note.h`). `Per-Note Controller` puts one of them, by
number, or the note's bend on an output; Play adds one when a player assigns
it. Controllers and bend that arrive up to 100 ms before a note are held and
start with it; per-note management Reset discards them.

Voice modes: Poly (a free lane first, then the oldest released one, then the oldest held note), Mono and Legato
(note stack, glide), Drone (one lane always gated).

## Modulation and performance

- Parameter input cables and mod routes add to the smoothed base parameter
  in its normalized range. Continuous sources retain their block mean; Gate
  sources retain each sample's value and timing. The signal is scaled by the
  signed amounts at the source and destination sockets, and routes also apply
  their saved depth. Continuous voice sources on global parameters use the mean
  over sounding voices. Gate sources instead use the strongest absolute sample,
  retaining its sign: overlapping gates do not amplify and release tails do not
  dilute them. Cross-part voice destinations retain the source's focus lane.
- Gate-modulated destinations process spans of identical effective parameters.
  Continuous input averages, control-rate clocks and gain ramps retain their
  original block window across spans. Existing anti-click smoothing still acts
  on parameter targets; for hard audio gating use a sample-rate VCA CV input.
  Control-rate algorithms (such as Wander and the sequencer transport) retain
  their own update cadence. Gate-valued waveforms declared as CV remain CV.
- Dark Reverb has no freeze input or parameter. Legacy saved freeze settings
  and routes are removed by patch sanitization; mix and width retain their keys.
- The engine publishes live views for the UI every fourth block, through
  atomics: each output's mean and peak for the *focus* voice (a gated lane,
  newest first), and each modulated parameter's current normalised value.
  The knobs' rings and the scopes read these.
- 32 macro knobs drive parameters through `rpdspx86::KnobBank<4, 8>`: four pages
  of eight, with pickup so a hardware knob doesn't jump a value.
- MIDI clock (with the Clock profile on) drives `rpdspx86::transport`, which
  sequencers and clock dividers read; otherwise an internal tempo runs.

## Step sequencer and arpeggiator

Each part (Note In) can run `seq::Generator` (src/core/step_sequencer.*), a
port of Pico2Seq's polymetric sequencer, with `arp::Arp`
(src/core/arpeggiator.*) for Arpeggiator mode. Its settings are plain data in
`Patch::sequencers`, keyed by Note In id.

- Edits from the UI go through `Engine::setSequencer`: the control thread
  stores them in the patch and posts a copy to a fixed mailbox (one letter per
  part in flight, so edits land in order). A commit carries them in the plan
  as well. Nothing recompiles for a step edit.
- On the audio thread the generator runs once per block, after the clock,
  over the block's span of beats `[from, to)`. Grid steps whose time falls in
  it are played; note-ons and note-offs are scheduled in a fixed queue and
  sent through the ordinary `noteOn` / `noteOff` with their own address
  (`clipGroup` -2), so voice allocation, glide and mono stacks treat them like
  any note. A stop, a relocation or a mode change ends what sounds.
- Keys reach the generator instead of voices while it captures them
  (Arpeggiator, or Sequencer with Transpose or Trigger keys). Turning capture
  on releases voices the keys had started.
- A note started by the generator stamps its lane with the step's Filter and
  Mod A-D values (`LaneInfo::seq`); the part's `GlobalInfo::seqLive` follows
  the lanes as they step. The Step Lanes module (`seq.lanes`) is the visible
  way to reach them, per voice or once.

## MIDI-CI

`CiResponder` is transport-agnostic: bytes in (`receive`), bytes out through a
callback, with a per-source MUID table. `Instrument` owns the device-specific
parts: the three profiles and what they switch, and the Property Exchange
resources, which are computed from the live patch at request time.
Subscriptions are tracked per peer; `X-Patch` sends full updates when the patch
changes, `X-ParamValues` sends partial updates for the parameters that moved.
Replies are chunked to the peer's receivable size.

`ci::Initiator` shares the responder's MUID: the responder hands it every
reply addressed to us and every subscription update a device sends. It runs
Discovery, PE capabilities (falling back to one request at a time when a device
doesn't answer), Get / Set / Subscribe with chunk reassembly and timeouts.
`RemoteDevices` (src/host) sits on top: it reads each device's ResourceList,
keeps the Launchpad's `X-ScaleSettings`, `X-PlayOptions` and `X-ScaleList`
current through subscriptions, and sends edits as a Set of the whole resource,
re-reading it when the device refuses. The UI renders each setting from the
resource's schema.

## The window

Seven views share one engine and one patch. Play puts expression and
modulation sources, sound controls, effects and the output mixer in one
workspace. Its routing editor shows sources alongside their destinations.
Presets shows the catalog and the current patch's MIDI inputs. Clip Player
handles MIDI file playback, seeking, recording and export. Intonation sets
up tuning, and Launchpad and MIDI-CI manage connected devices. Patch shows
the editable module graph. Patch controls write to the same `Patch` that
the graph displays.

The Play mixer shows the occupied stereo inputs of Final Output, or the
direct Outputs that feed the sound card when there is no Final Output.
Each channel keeps its level, pan and mute in the patch. The Master strip
controls the engine's stereo bus after the patch and reports the peaks sent
to the audio device. Direct Output channel meters measure before soft clipping
so they can show an overload while soft clipping is enabled.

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
