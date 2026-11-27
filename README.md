# Alembic

A polyphonic modular synthesizer for Windows where **every rpDSP block is a
module you can patch**, played over MIDI 2.0 and reachable over MIDI-CI.

MIDI2Sound was a fixed MIDI 2.0 test synth: one voice architecture, a test
bench for the protocol. Alembic keeps its proven plumbing (WASAPI output,
Windows MIDI Services with a WinMM fallback, a Direct2D immediate-mode UI) and
goes the other way on everything above it:

- **The instrument is a patch, not a fixed voice.** 69 module types wrap
  rpDSP's oscillators, physical models, filters, shapers, envelopes,
  modulators, sequencers, effects and dynamics. Voice modules run once per
  voice lane (up to 16), global modules once per patch; cables carry audio,
  CV, gates and V/oct pitch, and any output can also modulate any parameter.
- **MIDI 2.0 reaches every voice.** Per-note pitch bend, per-note pressure,
  per-note timbre and registered per-note controllers land on the voice they
  belong to; MIDI 1.0 and MPE are converted up to the same model.
- **MIDI-CI is a real responder, not a monitor.** Discovery, three Profiles
  (MPE, hardware macro knobs, clock follow) and Property Exchange with
  resources for the module catalogue, the whole patch and every parameter,
  with subscriptions. A MIDI-CI initiator can rebuild the patch remotely.
- **And an initiator too.** Alembic finds MIDI-CI devices on its MIDI ports
  and edits them over Property Exchange: a Launchpad Pro MIDI 2.0 running the
  IC-Alchemy firmware gets its scale and pad settings on their own page.
- **Tuned, not just twelve-tone.** Pico2Seq's library of 29 tunings (equal
  divisions, just intonation, historical temperaments, the Indian shrutis and
  xenharmonic systems) with each tuning's own scales. Pick one on the
  Intonation page and a linked Launchpad follows, and the other way round.
- **Nothing is wired behind your back.** MIDI reaches a voice only through a
  cable or a modulation route you can see. Adding a module cables the note into
  it (pitch, gate, velocity) as ordinary cables you can pull out or re-route.

The name: an alembic is the still that separates and recombines; the theme is
dark glass with a copper accent.

## What's in the box

| Part | Where | Notes |
|---|---|---|
| Engine | `src/core` | Patch compiler, 32-sample blocks, voice lanes, mod routes, lock-free queues |
| Modules | `src/core/modules_*.cpp` | 69 types; table below and `alembic-render --modules` |
| MIDI-CI responder and initiator | `src/ci` | Built on Microsoft's `MidiCiMessage.h` (vendored, MIT) |
| Intonation | `src/core/intonation.*` | Pico2Seq's tuning library (vendored, MIT, `src/third_party/pico2seq`) and the Launchpad's 61-scale numbering |
| Instrument | `src/host` | Engine + presets + MIDI-CI; what MIDI, UI and Property Exchange talk to |
| Windows app | `src/win` | WASAPI, Windows MIDI Services / WinMM in and out, Direct2D editor |
| Renderer | `src/cli` | `alembic-render`: plays a preset or patch file to a WAV, on any OS |
| Tests | `tests` | 44 unit tests, a thread test for sanitizers, MIDI2Sound and Launchpad interop |

73 factory presets ship in the app, in three groups:

- **The originals (1–12)**, which between them use every module type (a test
  checks this).
- **Pico2Seq (13–41)**: the 29 Pico2Seq factory voices in their original
  order, rebuilt from its voice chain (source, VCA, overdrive, ladder or SVF
  with its filter envelope, high-pass). The sequencer lanes each voice
  re-purposes (T60, Detune, Index, Focus…) are macros here.
- **The library (42–73)**: keys, basses, leads, pads, physical models, drums
  and sequences, plus eight experimental patches: Feedback Cathedral
  (self-regulating comb and amp-feedback bloom), Lorenz Choir (one attractor
  conducting every voice), Generative Garden (plays itself in 3 against 4),
  Spectral Smear, Clockwork Resonators, Symbiote (two oscillators
  cross-modulating), Doppelganger (a pitch tracker listens to the output and
  a ghost voice sings a fifth above what it hears) and Orrery (a closed ring
  of FM operators in golden-ratio orbits).

In the Pico2Seq and library presets a macro's starting position is the
sound as written; most start mid-travel, so the knob goes both ways.

## Building

rpDSP is a git submodule pinned to the commit this was built against:

```
git clone --recurse-submodules <this repo>
# or, in an existing clone
git submodule update --init
```

### Windows (Visual Studio 2022, recommended)

```
cmake -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
build\Release\Alembic.exe
```

If the **Windows MIDI Services Desktop App SDK Runtime** is installed
(default folder `C:\Program Files\Windows MIDI Services\Desktop App SDK Runtime`),
CMake generates the C++/WinRT projection with the Windows SDK's `cppwinrt.exe`
and the app talks native UMP. Otherwise it builds WinMM-only and says so at
configure time. Point `ALEMBIC_MIDI2_SDK_DIR` at another folder if needed.

### Cross-compiling from Linux (MinGW-w64)

```
cmake -B build-win -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake
cmake --build build-win
```

This produces `Alembic.exe`, `alembic-tests.exe` and `alembic-render.exe`,
statically linked, WinMM-only.

### Core, renderer and tests on Linux or macOS

```
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build && ctest --test-dir build
build/alembic-render --preset "Glass Formants" -o glass.wav
```

See [tests/README.md](tests/README.md) for sanitizer builds and the MIDI2Sound
interop test.

## Using it

The window has pages along the top; F2 to F9 switch between them.

| Page | What it's for |
|---|---|
| **Play** | The voice: a card per sound module with a knob per parameter, live output bars, and the envelope's shape with where the newest voice is in it |
| **Expression** | What each note does: pick velocity, pressure, timbre, per-note mod, release velocity or random, and route it to any parameter with a depth. Cables from the note show too and can be unplugged, so velocity can drive a filter instead of the level |
| **Mod** | Modulators with live scopes, and every route from them and from the 32 macros |
| **FX** | Effects, dynamics and the output |
| **Intonation** | The tuning library by family, the tonic, A4 (415 to 466 Hz), and the scales the chosen tuning offers; a circle shows one period with the scale's degrees and the notes you hold, and a list gives each degree in cents. **Link to Launchpad** keeps it and the Launchpad's tuning in step both ways |
| **Launchpad** | A Launchpad Pro MIDI 2.0's scale (root, scale, octave, layout) and pad settings (velocity, pressure mode and threshold, smoothing, channel) over MIDI-CI, kept in sync both ways |
| **MIDI-CI** | Alembic's responder, the devices it found with every resource they offer, and the traffic |
| **Patch** | The node canvas: every module, cable and route, for building patches by hand |

- **Knobs and modulation:** a knob with routes into it has a purple ring: the
  faint arc is the range the routes can reach, the bright arc and dot are where
  the parameter is right now. Right-click a knob to modulate it from any
  source (or a new LFO), or to remove a route. Or pick a source on Expression
  or Mod, press **Assign by clicking knobs**, and click knobs on any page;
  dragging up or down on a knob sets that route's depth. Esc or Done stops.
- **Presets:** the drop-down at the top left, or Program Change from MIDI.
  **Save** (Ctrl+S) writes the patch to `%APPDATA%\Alembic\Presets` as
  `<name>.alembic.json`; user presets follow the factory ones.
- **Patching (Patch page):** click a module in the left column to add it; it
  arrives with the note cabled in. Audio goes in on the left and out on the
  right. Modulation, gate and pitch go in at the top and out at the bottom.
  Drag from an output jack to an input jack. The bipolar **Amount** knob just
  inside each modulation jack starts at zero (12 o'clock) on an unconfigured
  socket. Drag up or down to adjust the amount, and double-click to reset to
  zero. The pointer turns left for negative and right for positive. A cable
  to a parameter jack applies the signed modulation
  to that parameter's knob value. Drag a patched input to move or remove its
  cable; right-click a cable to delete it; select a cable or module and press
  Delete. Drop a cable on a parameter in the inspector to make a modulation
  route (depth starts at 25%). Note In feeds voice modules; Last Note gives
  global modules (a sequencer, a drone) the newest note.
- **Canvas:** right-drag to pan, wheel to zoom, **Tidy** lays modules out
  by signal flow, **Fit** frames the patch. Click a module to select it, then
  click it again to zoom in and reveal its Play controls alongside the Amount
  knobs. Click outside the module or press Esc to restore the canvas view.
- **Playing:** the on-screen keyboard sends MIDI 2.0: where you press sets
  velocity, dragging up adds per-note pressure and sideways bends that note
  only. PC keys A W S E D F T G Y H U J K play an octave, Z and X shift it.
- **Macros:** 32 knobs in four pages of eight, all on screen; the page the
  hardware knobs control is lit. With the knob profile on, CC 16-23 move the
  current page and CC 24 steps through the pages; a knob waits for the hardware
  to reach its value (pickup) and shows dimmed until then. Right-click a macro
  to assign it by clicking knobs.
- **Launchpad:** pick the Launchpad (or All inputs) under MIDI; Alembic sends
  MIDI-CI Discovery to every open port that can answer and fills the
  Launchpad page when the firmware replies. **Find devices** asks again.
- **Intonation:** pick a tuning and the scale moves to the tuning's default if
  the old one isn't offered. Plain MIDI notes play the chosen pitches: in a
  twelve-note tuning each key keeps its name and only its pitch moves; in any
  other tuning consecutive keys are consecutive degrees from the tonic (note
  60 + tonic). A MIDI 2.0 note that carries its own pitch attribute (the
  Launchpad over USB) keeps that pitch. With **Link to Launchpad** on, the
  Launchpad's setting is adopted when it connects, and a change on either side
  then shows on the other; turning the link on pushes Alembic's setting. The
  setting and the link are kept in `settings.json`.
- **Devices:** MIDI and audio pickers in the top bar; the choice is kept in
  `%APPDATA%\Alembic\settings.json`.

Command line:

```
Alembic.exe --no-audio --no-midi      the editor alone (it renders the engine itself)
Alembic.exe --screenshot ui.png [--size 1600x960] [--frames 20]
            [--preset "Glass Formants"] [--select vcf] [--tab module|patch|ci] [--chord]
            [--page play|expression|mod|fx|intonation|launchpad|ci|patch]
```

`ALEMBIC_FORCE_WINMM=1` skips Windows MIDI Services.

## MIDI-CI

| | |
|---|---|
| Identity | SysEx ID `7D 00 00` (non-commercial), family `0002`, model `0001`, product instance "Alembic" |
| Categories | Profile Configuration and Property Exchange (0x0C), max SysEx 4096 |
| Profiles | `7D 00 00 41 01` MPE lower zone (off by default), `.. 41 02` hardware macro knobs (on), `.. 41 03` follow MIDI clock (on). The UI's chips and Set Profile messages change the same state, and changes are reported to peers |
| Property Exchange | `ResourceList`, `DeviceInfo`, `ChannelList`, `ProgramList` (paginated), `ChCtrlList`, `X-ModuleCatalog` (paginated), `X-Patch` (get/set, subscribable, full updates), `X-ParamValues` (get/set, subscribable, partial updates) |
| Transport | Windows MIDI Services: SysEx7 UMP on the same bidirectional connection. WinMM: F0..F7 on the output port paired with the input by name, so CI works over MIDI 1.0 too |

Replies larger than a peer's receivable size are chunked; unknown messages get
a NAK; messages for other MUIDs are ignored. The MIDI-CI page shows the MUID,
peers, subscribers, profiles and a log of the traffic.

As an **initiator** (same MUID, `src/ci/ci_initiator.h`), Alembic sends
Discovery on the open ports, asks each Property Exchange device for its PE
capabilities and `ResourceList`, and can Get, Set and Subscribe to any
resource, reassembling chunked replies and answering subscription updates.
For a device that offers `X-ScaleSettings` and `X-PlayOptions` (the
Launchpad Pro MIDI 2.0 firmware) it reads and subscribes to both, plus
`X-ScaleList` for the scale names, and edits them from each resource's own
schema, so a setting the firmware adds later shows up without an Alembic
change. A Set the device refuses puts its value back on screen.

Firmware with intonation adds `tuning` and `a4Tenths` to `X-ScaleSettings`
and offers `X-TuningList` (the library, with each tuning's scales). Alembic
reads it, and while the link is on it sends tuning, root, A4 and scale in one
Set so the device never sees a tuning with a scale it doesn't offer.

## Modules and the rpDSP code inside them

Generated by `alembic-render --modules`.

| Category | Module | Type | Runs | rpDSP inside |
|---|---|---|---|---|
| I/O | Note In | `io.note` | voice | (engine) MIDI 2.0 note + per-note controllers |
| I/O | Last Note | `io.lastnote` | global | (engine) newest note for global modules |
| I/O | Voice Out | `io.voice` | voice | equalPowerPanLeft/Right |
| I/O | Controls | `io.controls` | global | (engine) |
| I/O | Macros | `io.macros` | global | KnobBank<4, 8>, PickupKnob (in the engine) |
| I/O | Output | `io.out` | global | RmsPeakMeter, softClip, dbToGain |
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

"recipe" means one of rpDSP's documented recipes (in `DSPFunctions.h` /
`algorithm.h`) wrapped as a module; "(engine)" means the module is engine
plumbing rather than DSP. The engine itself also uses `ParameterSmoother`
(every parameter is smoothed per block), `CallbackPerformanceMeter` (the CPU
meter), `transport` (clock divisions and external MIDI clock) and the
`realtime.h` denormal guard.

### rpDSP coverage

31 of rpDSP's 35 headers are used (some through others, like
`pickup_knob.h` via `knob_bank.h` and `delay_line.h` via `effects.h`). The four
that are not:

| Header | Why not |
|---|---|
| `hardware_interpolator.h` | Raspberry Pi Pico interpolator hardware (`hardware/interp.h`); software paths in Alembic cover the same maths |
| `uclock_bridge.h` | Arduino uClock glue; on Windows, MIDI clock arrives as UMP and drives `transport` directly |
| `control_surface.h` | Multiplexed slider/ADC scanning and button debouncing for hardware panels |
| `world.h` | The Garden board's I/O abstraction |

`DarkReverb` runs with its float storage; the half-float storage option is a
memory saver for microcontrollers.

## Status

Verified here (Linux and a MinGW cross-build): the unit tests, sanitizer runs,
the interop test against MIDI2Sound's own MIDI-CI initiator, the interop test
that drives the Launchpad firmware's own MIDI-CI code (including the intonation
link and a pitch-by-pitch check of every tuning against the firmware's), offline renders of every
preset, and a full link of the Windows app. Not yet run on Windows: the app
itself (so the new pages have not been seen on screen), WASAPI, both MIDI
backends, MIDI-CI against hardware, and the Windows MIDI Services build (it
needs MSVC and the SDK runtime). The pull request lists what to check.
