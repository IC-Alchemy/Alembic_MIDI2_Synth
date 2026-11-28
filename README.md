# Alembic

A polyphonic modular synthesizer for Windows where **every [rpDSP](https://github.com/IC-Alchemy/rpDSPx86) block is a module you can patch**, played over MIDI 2.0 and configurable over MIDI-CI.

- **Per-voice MIDI 2.0:** Per-note pitch bend, pressure, timbre, and registered per-note controllers route directly to their target voice. MIDI 1.0 and MPE input are up-converted to the same voice model.
- **MIDI-CI responder:** Implements Discovery, three Profiles (MPE, hardware macro knobs, clock follow), and Property Exchange—exposing resources for the module catalogue, the full patch, and all parameters (with subscriptions). A MIDI-CI initiator can reconstruct or edit the patch remotely.
- **MIDI-CI initiator:** Scans open MIDI ports for MIDI-CI devices and edits them via Property Exchange. If a Launchpad Pro MIDI 2.0 running the IC-Alchemy firmware is connected, its scale and pad settings appear on a dedicated page.
- **Microtonal and alternate tunings:** Includes Pico2Seq's library of 29 tunings (equal divisions, just intonation, historical temperaments, and xenharmonic systems) along with each tuning's associated scales. Selecting a tuning on the Intonation page updates a linked Launchpad, and vice versa.
- **Explicit patching:** MIDI data only reaches a voice through visible cables or modulation routes. Adding a module automatically patches pitch, gate, and velocity into it using standard cables that you can unplug or reroute at any time.

*(Named after the distillation apparatus; styled with a dark glass UI and copper accents.)*

## What's in the box

| Part | Where | Notes |
|---|---|---|
| Engine | `src/core` | Patch compiler, 32-sample blocks, voice lanes, mod routes, lock-free queues |
| Modules | `src/core/modules_*.cpp` | 69 types; see table below or run `alembic-render --modules` |
| MIDI-CI responder and initiator | `src/ci` | Built on Microsoft's `MidiCiMessage.h` (vendored, MIT) |
| Intonation | `src/core/intonation.*` | Pico2Seq's tuning library (vendored, MIT, `src/third_party/pico2seq`) and the Launchpad's 61-scale numbering |
| Instrument | `src/host` | Engine + presets + MIDI-CI; interfaces with MIDI, UI, and Property Exchange |
| Windows app | `src/win` | WASAPI, Windows MIDI Services / WinMM I/O, Direct2D editor |
| Renderer | `src/cli` | `alembic-render`: renders a preset or patch file to a WAV offline on any OS |
| Tests | `tests` | 123 unit tests, a thread test for sanitizers, MIDI2Sound and Launchpad interop |

106 factory presets ship in the app. The renderer uses zero-based indexes.

- **The originals (0–12):** The original single-part patches.
- **Pico2Seq (13–41):** The 29 Pico2Seq factory voices in their original order, rebuilt from its voice chain (source, VCA, overdrive, ladder or SVF with its filter envelope, high-pass). The sequencer lanes each voice repurposes (T60, Detune, Index, Focus, etc.) are mapped to macros here.
- **The library (42–73):** Keys, basses, leads, pads, physical models, drums, and sequences, plus eight experimental patches: Feedback Cathedral (self-regulating comb and amp-feedback bloom), Lorenz Choir (one attractor conducting every voice), Generative Garden (plays itself in 3 against 4), Spectral Smear, Clockwork Resonators, Symbiote (two oscillators cross-modulating), Doppelganger (a pitch tracker listens to the output and a ghost voice sings a fifth above what it hears), and Orrery (a closed ring of FM operators in golden-ratio orbits).
- **Combos (74–81):** Six two-part splits on MIDI channels 1 and 2, plus Choir Bells and Silk Harmonica, which layer both parts on channel 1.
- **Ensembles (82–89):** Eight parts on MIDI channels 1–8, each with its own voice allocation and Final Output mixer channel.
- **Pressure Pads (90–97)** gives eight-voice pads that swell independently above 25% per-note pressure. Reverb and delay can carry a note into the next chord after you ease off.
- **Future Bass (98–105)** gives eight monophonic post-dubstep basses with a centered sine or triangle sub, tempo-locked mids, and smoothed aftertouch.

For the Launchpad Pro MIDI 2.0, select the device on the **Launchpad** page and set **Pressure** to **Poly** and **Pressure threshold** to **Instant**. Alembic sends these settings to the firmware over MIDI-CI. The preset dropdown lists the Pressure Pads at **091–098**. Start with a light chord and lean into one pad at a time. For **Antenna Choir**, **Copper Rain**, and **Paper Satellites**, your strongest held pad also raises the shared delay feedback and wet level.

In the Pico2Seq and library presets, a macro's default position reflects the sound as written; most start mid-travel so the knob can modulate in both directions.

### Playing Future Bass

Select **099–106** in the preset dropdown. Start around F1–C2 (MIDI 29–36) and hold a note across a full bar to hear the changes. Strike at different velocities, then lean into the held note for a second timbre change. The patterns follow transport at 140 BPM by default. Start on the downbeat for the written Antimatter Jaw phrase. Overlap notes for short pitch slides and retriggered articulation.

| Preset | Clocked midrange | Strike velocity | Aftertouch |
|---|---|---|---|
| **Antimatter Jaw** | Two quarter-note womps, four sixteenths, then a closing womp | Vowel position | Wavefold drive |
| **Slipstream Maw** | Quarter-note FM growl and eighth-note-triplet formant | Through-zero FM index | Upper formant frequency |
| **Pressure Lock** | Quarter-note triplet wah with sync stabs on a sixteenth-note grid | Ladder resonance | Wah depth |
| **Lattice Shards** | Sample-and-held reverse-sync sweep with sixteenth-note accents | Diode-ring carrier bleed | Comb feedback |
| **Tidal Engine** | Eighth-note spectral crossfades under a half-note harmonic scan | DSF partial spacing | Frequency-shift offset |
| **Debris Choir** | Five-step eighth-note response against a quarter-note-triplet formant | Low formant grain decay | Crossfade into the upper formant |
| **Event Horizon** | Half-note filter sweeps around 32nd-note phase-modulation bursts | Modulator pulse width | Oscillator feedback |
| **Null Piston** | Three to eleven hits per bar on a sixteenth-note grid | Pattern density | Resonator spacing and decay |

## Building

rpDSP comes from [rpDSPx86](https://github.com/IC-Alchemy/rpDSPx86), our Windows x64 build of [rpDSP](https://github.com/IC-Alchemy/rpdsp) (same `rpdsp` namespace and headers, float reverb tank and float delay storage). It is a git submodule pinned to the commit this was built against:

    git clone --recurse-submodules https://github.com/IC-Alchemy/Amblemic_MIDI2_Synth.git
    # or, in an existing clone
    git submodule update --init

### Windows (Visual Studio 2022, recommended)

    cmake -B build -G "Visual Studio 17 2022" -A x64
    cmake --build build --config Release
    build\Release\Alembic.exe

If the **Windows MIDI Services Desktop App SDK Runtime** is installed (default folder `C:\Program Files\Windows MIDI Services\Desktop App SDK Runtime`), CMake generates the C++/WinRT projection using the Windows SDK's `cppwinrt.exe` and the app communicates via native UMP. Otherwise, it falls back to a WinMM-only build and logs this at configure time. Point `ALEMBIC_MIDI2_SDK_DIR` at another folder if needed.

### Cross-compiling from Linux (MinGW-w64)

    cmake -B build-win -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake
    cmake --build build-win

This produces statically linked, WinMM-only builds of `Alembic.exe`, `alembic-tests.exe`, and `alembic-render.exe`.

### Core, renderer and tests on Linux or macOS

    cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build && ctest --test-dir build
    build/alembic-render --preset "Glass Formants" -o glass.wav
    build/alembic-render --preset "Full Band" --channels 1-8 --summary
    build/alembic-render --preset "Antenna Choir" --pressure 0.8 --hold 3 --tail 8 -o choir.wav
    build/alembic-render --preset "Antimatter Jaw" --notes 36 --velocity 0.65 --pressure 0.5 --hold 2 --tail 0.5 -o jaw.wav

The renderer plays MIDI channel 1 by default. Use `--channels` with a single channel,
a comma-separated list, or a range from 1 to 16 to audition a preset's parts.
Pass `--pressure 0..1` to send polyphonic aftertouch with each rendered note.

See [tests/README.md](tests/README.md) for sanitizer builds and the MIDI2Sound interop test.

## Using it

The top navigation bar switches between pages (also mapped to F2–F10):

| Page | Function |
|---|---|
| **Play** | Voice controls: one card per sound module with parameter knobs, live output meters, and an envelope display showing the active stage of the newest voice |
| **Expression** | Per-note routing: map velocity, pressure, timbre, per-note mod, release velocity, or random values to any parameter with adjustable depth. Note cables are visible and removable, allowing velocity to modulate a filter instead of amplitude |
| **Mod** | Modulators with live scopes, plus a list of all active routes from modulators and the 32 macros |
| **FX** | Global effects, dynamics, and master output |
| **Intonation** | Tuning library grouped by family, tonic selection, A4 reference (415–466 Hz), and available scales. Includes a circular pitch display showing scale degrees and held notes, plus a degree list in cents. **Link to Launchpad** keeps tuning synced bidirectionally with a connected Launchpad |
| **Launchpad** | Bidirectional MIDI-CI control over a Launchpad Pro MIDI 2.0's scale (root, scale, octave, layout) and pad settings (velocity, pressure mode/threshold, smoothing, channel) |
| **MIDI-CI** | Status of Alembic's responder, discovered devices with their exposed resources, and a live MIDI-CI message log |
| **Patch** | Node-based canvas showing all modules, cables, and modulation routes for manual patching |
| **Clip Player** | Open a Standard MIDI File (`.mid`) or MIDI Clip File (`.midi2`), or record what you play, and follow it on a grand staff, piano roll, pitch-class wheel, and expression plot |

- **Knobs and modulation:** A knob with active modulation routes displays a purple ring: the faint arc shows the full modulation range, while the bright arc and dot show the current value. Right-click a knob to assign a modulation source (or create a new LFO) or remove existing routes. Alternatively, select a source on the Expression or Mod page, click **Assign by clicking knobs**, and click target knobs on any page (drag up/down on a knob to set depth). Press Esc or Done to exit assignment mode.
- **Presets:** Select via the top-left dropdown or MIDI Program Change. **Save** (Ctrl+S) writes patches to `%APPDATA%\Alembic\Presets` as `<name>.alembic.json`; user presets are listed after the factory presets.
- **Patching (Patch page):** Click a module in the left sidebar to add it to the canvas with note inputs pre-wired. Audio flows left-to-right (inputs on the left, outputs on the right); modulation, gate, and pitch flow top-to-bottom. Drag from an output jack to an input jack to connect. The **Amount** control inside each modulation input scales or inverts the incoming signal. Patching a cable to a parameter jack sums its modulation with the knob's base value. Drag a patched input to move or unplug it, right-click a cable to delete it, or select a cable/module and press Delete. Dropping a cable onto a parameter in the inspector creates a modulation route (defaulting to 25% depth). **Note In** feeds polyphonic voice modules; **Last Note** feeds the most recent note to global modules (such as sequencers or drones).
- **Canvas navigation:** Right-drag to pan, scroll wheel to zoom, **Tidy** to auto-arrange modules by signal flow, and **Fit** to frame the entire patch.
- **Playing:** The on-screen keyboard outputs MIDI 2.0: vertical click position sets velocity, dragging vertically adds per-note pressure, and dragging horizontally bends that specific note. Computer keys `A W S E D F T G Y H U J K` play one octave; `Z` and `X` shift octaves.
- **MIDI files** (`.mid`, `.midi`, `.midi2`) open with **Ctrl+O**. Standard MIDI Files of format 0 and 1 are supported, including tempo changes and SMPTE timing. Press **Space** on the Clip Player page to play or pause, click or drag the timeline to seek, and use **Stop** to return to the beginning. The staff, piano roll, and expression plot show four seconds on either side of the playhead. Clips sound through the selected Alembic patch. Embedded Program Change and SysEx messages are skipped. Seeking re-triggers notes held at the destination.
- **Recording:** **Ctrl+R** (or **Record** on the Clip Player page) records the MIDI coming into Alembic from the selected MIDI inputs and the on-screen keyboard, from any page; a red **REC** chip in the top bar shows the take is running. The take starts at the first message you play, and starting a recording stops clip playback. Press Ctrl+R again to stop: the take is saved to `%APPDATA%\Alembic\Recordings` as `Take <date> <time>.midi2` and loads into the Clip Player. Closing Alembic or opening a file while recording also stops and saves the take. **Save As…** writes the loaded clip as `.midi2` (lossless) or `.mid`; a `.mid` keeps notes, controllers, pressure and channel pitch bend at MIDI 1.0 resolution but drops per-note pitch bend and per-note controllers.
- **Macros:** 32 knobs arranged in four banks of eight. The active hardware-controlled bank is highlighted. With the macro knob profile enabled, CC 16–23 control the current bank and CC 24 cycles through banks. Knobs use pickup behavior (remaining dimmed until the hardware controller reaches the stored value). Right-click a macro to map it using click-to-assign mode.
- **Launchpad:** Select the Launchpad (or All inputs) in the MIDI menu. Alembic broadcasts MIDI-CI Discovery to all open bidirectional ports and populates the Launchpad page once the firmware responds. Click **Find devices** to re-scan.
- **Intonation:** Changing the tuning resets the scale to that tuning's default if the previous scale is unavailable. Standard MIDI notes map to the active pitches: in 12-tone tunings, keys retain their standard note names with adjusted pitches; in non-12-tone tunings, consecutive keys map to consecutive scale degrees starting from the tonic (MIDI note 60 + tonic). MIDI 2.0 notes carrying explicit pitch attributes (such as from the Launchpad over USB) preserve their incoming pitch. When **Link to Launchpad** is enabled, Alembic adopts the Launchpad's settings upon connection and syncs subsequent changes in both directions; enabling the link pushes Alembic's current settings to the hardware. Tuning and link states are saved in `settings.json`.
- **Devices:** Select MIDI and audio interfaces from the top bar; selections persist in `%APPDATA%\Alembic\settings.json`.

Command-line flags:

    Alembic.exe --no-audio --no-midi      runs the editor standalone (renders audio internally)
    Alembic.exe --screenshot ui.png [--size 1600x960] [--frames 20]
                [--preset "Glass Formants"] [--select vcf] [--tab module|patch|ci] [--chord]
                [--page play|expression|mod|fx|intonation|launchpad|ci|patch|clip]
    Alembic.exe --clip performance.midi2
    Alembic.exe song.mid                  opens a .mid, .midi or .midi2 in the Clip Player

Set `ALEMBIC_FORCE_WINMM=1` to bypass Windows MIDI Services.

## Network MIDI 2.0 on Windows

With a Windows MIDI Services build that includes Network MIDI 2.0, connect
to a peer in Network MIDI Setup, then select its endpoint in Alembic’s MIDI
menu. Windows MIDI Services owns the UDP session and exposes the resulting
UMP endpoint to Alembic. The Wi-Fi or Ethernet test is to play notes across
that endpoint and then run **Find devices** and read the peer’s ResourceList.
[Windows Network MIDI 2.0 transport](https://microsoft.github.io/MIDI/kb/network-midi2-transport/)

## MIDI 2.0 relative controllers

Relative registered and assignable messages adjust the matching absolute
controller. Alembic accumulates the signed deltas in 32-bit controller units
and clamps at the controller's endpoints. The recorder saves the resolved
absolute values, so replaying a take sets the same macro values each time.
[Relative controller guidance](https://midi.org/midi-2-0-protocol-using-relative-registered-assignable-controls)

## MIDI-CI

| | |
|---|---|
| Identity | SysEx ID `7D 00 00` (non-commercial), family `0002`, model `0001`, product instance "Alembic" |
| Categories | Profile Configuration and Property Exchange (0x0C), max SysEx 4096 |
| Profiles | `7D 00 00 41 01` MPE lower zone (off by default), `.. 41 02` hardware macro knobs (on), `.. 41 03` follow MIDI clock (on). UI toggles and Set Profile messages update the same state and notify peers |
| Property Exchange | `ResourceList`, `DeviceInfo`, `ChannelList`, `ProgramList` (paginated), `ChCtrlList`, `X-ModuleList` (paginated), `X-Patch` (get/set, subscribable, full updates), `X-ParamValues` (get/set, subscribable, partial updates) |
| Transport | Windows MIDI Services: SysEx7 UMP over the same bidirectional connection. WinMM: `F0..F7` on output ports paired by name with input ports, enabling CI over MIDI 1.0 |

The MIDI-CI responder uses format 2 for its MUID and accepts older format 1 messages. Property Exchange follows the v1.2 rules for ASCII JSON. Requests for flow control or a different encoding receive statuses 406 or 415. Replies exceeding a peer's max receivable size are chunked; unrecognized messages receive a NAK; messages addressed to other MUIDs are ignored. The MIDI-CI page displays the local MUID, active peers, subscribers, profile states, and a traffic log.

As an **initiator** (sharing the same MUID, `src/ci/ci_initiator.h`), Alembic broadcasts Discovery on open ports, queries Property Exchange devices for capabilities and `ResourceList`, and supports Get, Set, and Subscribe operations—handling chunk reassembly and subscription updates. When connecting to a device exposing `X-ScaleSettings` and `X-PlayOptions` (such as the Launchpad Pro MIDI 2.0 firmware), Alembic reads and subscribes to both along with `X-ScaleList` for scale names. UI controls are generated dynamically from each resource's schema, allowing new firmware settings to appear without modifying Alembic. If a device rejects a Set request, the UI reverts the value.

Firmware supporting intonation adds `tuning` and `a4Tenths` to `X-ScaleSettings` and exposes `X-TuningList` (containing the tuning library and valid scales per tuning). While linked, Alembic bundles tuning, root, A4, and scale into a single Set message so the device never receives an invalid tuning/scale combination.

## Modules and the rpDSP code inside them

Generated by `alembic-render --modules`.

| Category | Module | Type | Runs | rpDSP inside |
|---|---|---|---|---|
| I/O | Note In | `io.note` | voice | MIDI notes and per-note controllers for one part. Use up to eight Note Ins, each with its own input, group, channel, voice settings, glide and bend range. |
| I/O | Last Note | `io.lastnote` | global | (engine) newest note for global modules |
| I/O | Voice Out | `io.voice` | voice | equalPowerPanLeft/Right |
| I/O | Controls | `io.controls` | global | (engine) |
| I/O | Macros | `io.macros` | global | KnobBank<4, 8>, PickupKnob (in the engine) |
| I/O | Output | `io.out` | global | Stereo output with volume, soft clip and meters. When there is no Final Output, all Outputs sum directly to the sound card. |
| I/O | Final Output | `io.final` | global | Eight stereo channels with level, balance, mute and meters. Feeds the sound card and is added automatically with the second Note In or when merging presets. |
| I/O | Analyzer | `io.analyzer` | global | YinPitchDetector, ZeroCrossingPitchDetector, RmsPeakMeter, OnePoleLowpass |
| Sources | Basic Osc | `osc.basic` | voice | Phasor, SineOscillator, TriangleOscillator, SawOsc, SquareOsc |
| Sources | B-Spline Osc | `osc.bspline` | voice | BSplineSawOsc, BSplineSquareOsc |
| Sources | Hard Sync | `osc.sync` | voice | HardSyncSaw |
| Sources | Hypersaw | `osc.hypersaw` | voice | Hypersaw (7 BSplineSawOsc) |
| Sources | Noise | `osc.noise` | voice or global | NoiseOscillator (XorShift32), OnePoleLowpass |
| Sources | PD Morph | `osc.pdmorph` | voice | osc_pdmorph recipe |
| Sources | Feedback FM | `osc.fbfm` | voice | osc_fbfm recipe |
| Sources | Chaos Drift | `osc.chaos` | voice | osc_chaosdrift recipe |
| Sources | Tri-Square Morph | `osc.morph` | voice | osc_morphtsq recipe |
| Sources | Through-Zero FM | `osc.tzfm` | voice | osc_tzfm recipe |
| Sources | DSF | `osc.dsf` | voice | osc_dsf recipe |
| Sources | Formant | `osc.formant` | voice | osc_formant recipe |
| Sources | Reverse Sync | `osc.revsync` | voice | osc_revsync recipe |
| Sources | Prism | `osc.prism` | voice | osc_prism recipe |
| Physical | Karplus-Strong | `phys.ks` | voice | KarplusStrongVoice |
| Physical | Plucked String | `phys.string` | voice | PluckedStringVoice |
| Physical | Extended String | `phys.eks` | voice | ExtendedKarplusStrongVoice |
| Physical | Braided Modes | `phys.braid` | voice | res_braid recipe |
| Physical | Tension Mode | `phys.tension` | voice | res_tension recipe |
| Physical | Amp Feedback | `phys.gtrfb` | voice | gtr_feedback recipe |
| Physical | Classic Voice | `synth.voice` | voice | TriggeredSynthVoice, classicThreeSawSubtractivePreset, noisePluckPreset |
| Filters | Ladder | `filt.ladder` | voice | LadderFilter |
| Filters | State Variable | `filt.svf` | voice | StateVariableFilter |
| Filters | Biquad LP | `filt.biquad` | voice | BiquadLowpass |
| Filters | One Pole | `filt.onepole` | voice or global | OnePoleLowpass, DcBlocker |
| Filters | Diode SVF | `filt.diode` | voice | filt_diodesvf recipe |
| Filters | Vowel | `filt.vowel` | voice | filt_vowel recipe |
| Filters | Tuned Comb | `filt.comb` | voice | CombFilter, AllpassFilter |
| Shapers | Drive | `shape.drive` | voice | Waveshaper |
| Shapers | Memory Fold | `shape.fold` | voice | fx_memoryfold recipe |
| Shapers | Diode Ring | `shape.ring` | voice | ringmod_diode recipe |
| Shapers | Octave Down | `shape.octdown` | voice | pitch_octdown recipe |
| Shapers | Frequency Shift | `shape.shift` | voice or global | FrequencyShifter, fx_freqshift recipe |
| Envelopes | ADSR | `env.adsr` | voice or global | ADSR |
| Envelopes | Analog ADSR | `env.analog` | voice or global | AnalogAdsr |
| Envelopes | RC Envelope | `env.rc` | voice or global | adsr_analog recipe |
| Envelopes | Looping AD | `env.loopad` | voice or global | env_loopad recipe |
| Envelopes | Follower | `env.follow` | voice or global | EnvelopeFollower |
| Modulation | LFO | `mod.lfo` | voice or global | Phasor, XorShift32, transport divisions |
| Modulation | Smooth Random | `mod.randcubic` | voice or global | lfo_randcubic recipe |
| Modulation | Hesitate | `mod.hesitate` | voice or global | lfo_hesitate recipe |
| Modulation | Lorenz | `mod.lorenz` | voice or global | chaos_lorenz recipe |
| Modulation | Wander | `mod.wander` | voice or global | cv_wander recipe, LinearSmoother |
| Utility | VCA | `util.vca` | voice or global | (engine) |
| Utility | Mixer | `util.mix` | voice or global | (engine) |
| Utility | Attenuverter | `util.cv` | voice or global | (engine) |
| Utility | Slew | `util.slew` | voice or global | smooth_catchup recipe, LinearSmoother |
| Utility | Quantizer | `util.quant` | voice or global | kScaleTable, kScaleNames |
| Utility | Sample & Hold | `util.sh` | voice or global | XorShift32 |
| Sequencing | Rhythm Sequencer | `seq.gates` | global | RhythmGateSequencer, GatePattern, ParameterTrack, transport, kScaleTable |
| Sequencing | Motion Recorder | `seq.motion` | global | JoystickRecorder, cubicLagrangeInterpolate |
| Effects | Dark Reverb | `fx.dark` | global | DarkReverb |
| Effects | Room | `fx.room` | global | StereoSchroederReverb (SchroederReverb, CombFilter, AllpassFilter) |
| Effects | Delay | `fx.delay` | global | Delay, DelayLine (cubic reads) |
| Effects | Tape Delay | `fx.tape` | global | TapeDelay (delay_tape recipe) |
| Effects | BBD Delay | `fx.bbd` | global | BbdDelay (delay_bbd recipe) |
| Effects | Chorus | `fx.chorus` | global | Chorus |
| Effects | Allpass Swarm | `fx.swarm` | global | fx_swarm recipe |
| Effects | Diffuser | `fx.diffuse` | global | fx_diffuse recipe |
| Effects | Grain Cloud | `fx.grain` | global | gran_cloud recipe |
| Dynamics | Compressor | `dyn.comp` | global | Compressor (CompressorStaticCurve, GainReductionSmoother, EnvelopeFollower) |
| Dynamics | FET Compressor | `dyn.fbcomp` | global | comp_feedback recipe |

"recipe" refers to rpDSP's documented DSP recipes (in `DSPFunctions.h` / `algorithm.h`) wrapped as modules; "(engine)" indicates engine routing or plumbing rather than DSP code. The engine also uses `ParameterSmoother` (per-block parameter smoothing), `CallbackPerformanceMeter` (CPU meter), `transport` (clock divisions and external MIDI clock), and the `realtime.h` denormal guard.

### rpDSP coverage

31 of rpDSP's 35 headers are used (some transitively, such as `pickup_knob.h` via `knob_bank.h` and `delay_line.h` via `effects.h`). The remaining four are excluded:

| Header | Reason |
|---|---|
| `hardware_interpolator.h` | Targets Raspberry Pi Pico interpolator hardware (`hardware/interp.h`); software paths in Alembic handle the same math |
| `uclock_bridge.h` | Arduino uClock integration; on Windows, MIDI clock arrives via UMP and drives `transport` directly |
| `control_surface.h` | Multiplexed slider/ADC scanning and button debouncing for physical hardware panels |
| `world.h` | I/O abstraction specific to the Garden hardware board |

`DarkReverb` is configured to use 32-bit float storage rather than the half-float option intended for memory-constrained microcontrollers.

## Status

Verified on Linux and via MinGW cross-builds: unit tests, sanitizer runs, interop testing against MIDI2Sound's MIDI-CI initiator, interop testing against the Launchpad firmware's MIDI-CI stack (including the intonation link and pitch-by-pitch verification across all tunings), offline rendering of all factory presets, and linking the Windows executable. 

Not yet tested on native Windows: running the GUI application (the new pages have not been verified on screen), WASAPI audio output, native MIDI backends, MIDI-CI against physical hardware, and the Windows MIDI Services build (which requires MSVC and the SDK runtime). See the pull request for the verification checklist.

## Credits and third-party code

- **Ladder filter.** rpDSP's `LadderFilter` (the `filt.ladder` module) is the Huovilainen "New Moog" model, after Vesa Välimäki and Antti Huovilainen, "Oscillator and Filter Algorithms for Virtual Analog Synthesis", *Computer Music Journal* 30(2), 2006. The code is ported from Richard van Hoesel's ladder filter for the Teensy Audio Library, with changes by Infrasonic Audio and IC Alchemy, under the MIT license kept in its header (`external/rpdsp/src/rpdsp/ladder.h`).
- **MIDI-CI messages.** `src/ci/third_party/microsoft/MidiCiMessage.h` and `src/win/midi2_initializer.hpp` come from Microsoft's [Windows MIDI Services](https://github.com/microsoft/MIDI), MIT license.
- **Tunings and scales.** `src/third_party/pico2seq` is IC Alchemy's Pico2Seq tuning library, MIT license.
- **Launchpad Pro.** The Launchpad Pro is a Novation device. The Launchpad Pro MIDI 2.0 firmware that Alembic talks to is independent firmware from IC Alchemy, built on the open Launchpad Pro firmware Novation released under a BSD license. Neither Alembic nor the firmware is made or endorsed by Novation.

## License

Alembic is free software under the GNU General Public License v3.0 (see `LICENSE`), the same license as rpDSP. The third-party files listed above keep their own licenses, which are compatible with it.
