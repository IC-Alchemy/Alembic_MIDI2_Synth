# Alembic

A polyphonic modular synthesizer for Windows where **every [rpDSP](https://github.com/IC-Alchemy/rpDSPx86) block is a module you can patch**, played over MIDI 2.0 and configurable over MIDI-CI.

Alembic is a polyphonic modular synth for Windows. Each [rpDSP](https://github.com/IC-Alchemy/rpDSPx86) block is a module you can patch. You play it over MIDI 2.0 and configure it over MIDI-CI. The name is the old distillation still; the UI is dark glass with copper trim.

- Per-note MIDI 2.0: pitch bend, pressure, timbre and registered per-note controllers go straight to their voice. MIDI 1.0 and MPE get up-converted to the same model.
- MIDI-CI responder: Discovery, three Profiles (MPE, macro knobs, clock follow) and Property Exchange for the module list, the patch and every parameter. Another initiator can rebuild or edit your patch remotely.
- MIDI-CI initiator: scans open ports and edits what it finds. A Launchpad Pro MIDI 2.0 on the IC Alchemy firmware gets its own page.
- Microtonal: Pico2Seq's 29 tunings and their scales, kept in sync with a linked Launchpad both ways.
- Nothing hidden: MIDI only reaches a voice through a cable or route you can see. New modules arrive with pitch, gate and velocity patched, and you can pull any of it.

## What's in here

The engine, patch compiler and 70 module types live in `src/core`, MIDI-CI in `src/ci`, the instrument and presets in `src/host`, the Windows app in `src/win`, and `alembic-render` (preset or patch to WAV, offline, any OS) in `src/cli`. Everything but `src/win` builds on Linux. The layers and the reasoning behind them are in [docs/design.md](docs/design.md).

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

Sanitizers and interop: [tests/README.md](tests/README.md).

## Playing it

Five views across the top

| View | Shortcut | Controls |
|---|---|---|
| Play | F2 | MIDI transport, sound controls with a part filter, expression mapping, modulation, effects and output |
| Intonation | F6 | Tuning, tonic, A4 (415–466 Hz), scales, pitch circle and Launchpad link |
| Launchpad | F7 | A Launchpad Pro MIDI 2.0's scale and pad settings over MIDI-CI |
| MIDI-CI | F8 | Responder state, discovered devices and live message log |
| Patch | F9 | Module and cable editing on the node canvas |

- In Play, F3 opens Expression, F4 opens Modulation and F5 opens Effects. F10 takes you to the Play transport. Use **Modulators** to adjust rate, shape and other controls, and **Routes** to edit what each source moves.
- A purple ring shows a knob's modulation. Right-click to add or remove a source. To assign one source to several knobs, select it, choose **Assign to knobs**, then click each target or drag to set depth. Press Esc to finish.
- Patching: click a module in the sidebar; it lands pre-wired. Audio runs left to right, control top to bottom. Drag out to in, right-click a cable to delete. Note In feeds poly voices, Last Note feeds global modules like sequencers.
- Canvas: right-drag pans, wheel zooms, Fit frames it all. Tidy lays it out by signal flow and keeps crossed cables to a minimum, one band per part. Hover a module and its cables light up while the rest fade.
- Use **On-screen keys** to play with the mouse. Click height is velocity, vertical drag is pressure, and sideways drag bends the note. `A W S E D F T G Y H U J K` plays an octave even with the keys hidden. `Z` and `X` shift octaves.
- Presets: dropdown or Program Change. Ctrl+S saves `<name>.alembic.json` to `%APPDATA%\Alembic\Presets`.
- Ctrl+O opens `.mid`, `.midi`, `.midi2` (SMF 0 and 1). In Play, press Space to play or pause and drag the scrubber to seek. Program Change and SysEx in files are skipped.
- Recording: Ctrl+R from any page, again to stop. Takes land in `%APPDATA%\Alembic\Recordings` as `Take <date> <time>.midi2`. Save As `.mid` drops per-note bend and per-note controllers.
- **View bank** selects which eight macros to show. **MIDI knobs** selects the bank driven by CC 16–23 with the macro profile enabled. Choose **Follow** to view the active MIDI bank. CC 24 advances that bank, and knobs use pickup.
- Launchpad: select it in the MIDI menu. Alembic sends Discovery and fills the page when the firmware answers. Find devices re-scans.
- Tuning: 12-tone tunings keep key names. Others map consecutive keys to consecutive degrees from MIDI note 60 + tonic. MIDI 2.0 notes with explicit pitch keep it. Turning on the Launchpad link pushes our settings; after that it syncs both ways.
- Devices: top bar, remembered in `%APPDATA%\Alembic\settings.json`.

Command-line flags:

    Alembic.exe --no-audio --no-midi      runs the editor standalone (renders audio internally)
    Alembic.exe --screenshot ui.png [--size 1600x960] [--frames 20]
                [--preset "Glass Formants"] [--select vcf] [--tab module|patch|ci] [--chord]
                [--page play|intonation|launchpad|ci|patch|expression|mod|fx]
    Alembic.exe --clip performance.midi2
    Alembic.exe song.mid                  opens a .mid, .midi or .midi2 in Play

`ALEMBIC_FORCE_WINMM=1` skips Windows MIDI Services.

## Network MIDI 2.0

On a Windows MIDI Services build with Network MIDI 2.0, connect a peer in Network MIDI Setup and pick its endpoint in the MIDI menu. To test, play across it, then Find devices and read its ResourceList. [Windows Network MIDI 2.0 transport](https://microsoft.github.io/MIDI/kb/network-midi2-transport/)

## Relative controllers

Relative registered and assignable messages nudge the matching absolute controller, clamped at the ends. Recordings store the resolved values, so a take replays the same every time. [Relative controller guidance](https://midi.org/midi-2-0-protocol-using-relative-registered-assignable-controls)

## MIDI-CI

| | |
|---|---|
| Identity | SysEx ID `7D 00 00` (non-commercial), family `0002`, model `0001`, product instance "Alembic" |
| Categories | Profile Configuration and Property Exchange (0x0C), max SysEx 4096 |
| Profiles | `7D 00 00 41 01` MPE lower zone (off by default), `.. 41 02` hardware macro knobs (on), `.. 41 03` follow MIDI clock (on). UI toggles and Set Profile messages update the same state and notify peers |
| Property Exchange | `ResourceList`, `DeviceInfo`, `ChannelList`, `ProgramList` (paginated), `ChCtrlList`, `X-ModuleList` (paginated), `X-Patch` (get/set, subscribable, full updates), `X-ParamValues` (get/set, subscribable, partial updates) |
| Transport | Windows MIDI Services: SysEx7 UMP over the same bidirectional connection. WinMM: `F0..F7` on output ports paired by name with input ports, enabling CI over MIDI 1.0 |

Format 2 MUID, format 1 still accepted. Property Exchange is v1.2 ASCII JSON; flow control or other encodings get 406 or 415. Big replies are chunked, unknown messages get a NAK.

As an initiator (`src/ci/ci_initiator.h`) Alembic does Get, Set and Subscribe. On a device with `X-ScaleSettings` and `X-PlayOptions`, like the Launchpad firmware, it builds controls from each resource's schema, so new firmware settings just appear. Firmware with intonation adds `tuning`, `a4Tenths` and `X-TuningList`; while linked, tuning, root, A4 and scale go in one Set so the device never sees a mismatched pair.

## Modules and the rpDSP inside them

Generated by `alembic-render --modules`.

<details>
<summary>All 70 modules</summary>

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

</details>

"recipe" is one of rpDSP's DSP recipes (`DSPFunctions.h` / `algorithm.h`) wrapped as a module. "(engine)" is plumbing, not DSP.

31 of rpDSP's 35 headers are in use. The other four are for hardware:

| Header | Reason |
|---|---|
| `hardware_interpolator.h` | Targets Raspberry Pi Pico interpolator hardware (`hardware/interp.h`); software paths in Alembic handle the same math |
| `uclock_bridge.h` | Arduino uClock integration; on Windows, MIDI clock arrives via UMP and drives `transport` directly |
| `control_surface.h` | Multiplexed slider/ADC scanning and button debouncing for physical hardware panels |
| `world.h` | I/O abstraction specific to the Garden hardware board |

## Status

Tested on Linux and MinGW cross-builds: unit tests, sanitizers, MIDI-CI interop with MIDI2Sound and the Launchpad firmware (tuning checked pitch by pitch), offline renders of every preset, and linking the Windows exe.

Not yet tested on real Windows: the GUI on screen, WASAPI, the native MIDI backends, MIDI-CI with physical hardware, and the Windows MIDI Services build. Treat those as unproven.

## Credits and third-party code

- **Ladder filter.** rpDSP's `LadderFilter` (the `filt.ladder` module) is the Huovilainen "New Moog" model, after Vesa Välimäki and Antti Huovilainen, "Oscillator and Filter Algorithms for Virtual Analog Synthesis", *Computer Music Journal* 30(2), 2006. The code is ported from Richard van Hoesel's ladder filter for the Teensy Audio Library, with changes by Infrasonic Audio and IC Alchemy, under the MIT license kept in its header (`external/rpdsp/src/rpdsp/ladder.h`).
- **MIDI-CI messages.** `src/ci/third_party/microsoft/MidiCiMessage.h` and `src/win/midi2_initializer.hpp` come from Microsoft's [Windows MIDI Services](https://github.com/microsoft/MIDI), MIT license.
- **Tunings and scales.** `src/third_party/pico2seq` is IC Alchemy's Pico2Seq tuning library, MIT license.
- **Launchpad Pro.** The Launchpad Pro is a Novation device. The Launchpad Pro MIDI 2.0 firmware that Alembic talks to is independent firmware from IC Alchemy, built on the open Launchpad Pro firmware Novation released under a BSD license. Neither Alembic nor the firmware is made or endorsed by Novation.

## License

Alembic is free software under the GNU General Public License v3.0 (see `LICENSE`), the same license as rpDSP. The third-party files listed above keep their own licenses, which are compatible with it.
