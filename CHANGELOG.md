# Changelog

All notable changes to Alembic are listed here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and version numbers
follow [Semantic Versioning](https://semver.org/). While the version starts
with 0, any release may change the patch format or MIDI-CI resources.

## [Unreleased]

Everything so far. The first release will be 0.1.0, the version in
`CMakeLists.txt`.

### Added
- Monitor page (F3), ported from MIDI2Sound: the last 20,000 incoming UMP
  packets with time, source, type, group, channel, decoded fields and raw
  words; category filters, pause, clear and auto-scroll. Live state shows
  packet statistics, group and channel activity, the engine's voice lanes
  (note, velocity, envelopes, pressure, filter cutoff), per-channel bend and
  pressure, controller values, and a scope and peak meters on the master
  output. MIDI threads feed it through a lock-free queue.
- MIDI logs (ported from MIDI2Sound's logger): REC on the Monitor page writes
  every incoming packet to `%APPDATA%\Alembic\Logs\midi_<date>_<time>.csv`
  from a background writer thread; EXPORT saves the packets the monitor
  shows (current filters) as CSV.
- Polyphonic modular engine with 70 patchable rpDSP modules, per-voice and
  global modules, and feedback cables.
- Desktop Moog Ladder (`filt.moog`): a nonlinear transistor-ladder model
  with tanh in every stage, solved implicitly each step (no unit delay in
  the feedback), cascaded half-band 2x/4x/8x oversampling, and cutoff and
  resonance read every sample for audio-rate filter FM. The rpDSP ladder
  (`filt.ladder`) is unchanged, so existing patches sound the same. New
  factory preset "Ladder Squelch" uses it.
- `filt.moog` Level parameter: a plain output gain (0..4, default 1) after
  the drive, which keeps the level steady above 1.

### Changed
- Factory presets that used the rpDSP ladder now use the Desktop Moog Ladder
  at 4x oversampling, with the same cutoff, resonance and compensation (the
  two match within 1 dB at small signal). Level holds each preset's render
  RMS within 0.2 dB of before, and the multi presets within 0.8 dB.
  Resonance and drive macros cover the same range as before. Pico2Seq
  "Analog" keeps the rpDSP ladder its firmware runs. The Moog costs more
  CPU: the engine takes about 2.5x to 7.5x as long to render these presets,
  and an 8-voice pad such as Hyper Stack goes from about 6% to 21% of one
  core. `kMoogQuality` in `src/host/preset_builder.h` sets all of them to 2x,
  which roughly halves the filter's share and needs no level changes.
- rpDSPx86's CPU profile (`RPDSP_CPU`) now applies to Alembic. The build
  scripts default to `portable`, so their binaries run on any x86-64 CPU;
  `scripts\build-alembic.ps1 -Zen3` and `scripts/build-linux.sh --znver3`
  tune for Zen 3. A plain `cmake` build defaults to `avx2` when the build
  machine has AVX2 and FMA; cross builds, such as the MinGW release, stay
  `portable`. Before this, the profile was ignored and every build was
  portable. The scripts build against the submodule instead of their own
  clone.
- Per-note MIDI 2.0: pitch bend, pressure, timbre and per-note controllers.
  MIDI 1.0 and MPE are up-converted to the same model.
- Visible MIDI routing: Note In modules, several side by side on their own
  MIDI sources.
- Front panel views: Play, Intonation, Launchpad, MIDI-CI and Patch, with
  modulation rings, attenuverters and zero-centred modulation knobs.
- MIDI-CI responder and initiator: Discovery, Profiles and Property Exchange,
  aligned with the Common Rules for Profiles and Property Exchange.
- 29 tunings and their scales from Pico2Seq, with a two-way link to the
  Launchpad Pro MIDI 2.0 firmware.
- Factory presets, including the Pico2Seq voices, combo and ensemble
  presets, and mixing several presets into one output.
- MIDI file and clip playback, recording to `.mid`, and the `alembic-render`
  offline renderer.
- Patch canvas Tidy auto-layout.
- Play shows modulation visually: a colour and badge per source, lines from a
  source to everything it moves (through attenuverters and slews too),
  per-source ring segments and badges on knobs, and a graph beside each link
  to scale or invert it. Module cards are more compact.
- CI on Linux, MinGW and MSVC, and a tag-driven release workflow.
- A bus compressor after the Final Output mixer, on by default, with its
  controls in the mixer panel.

### Changed
- Envelope retriggers, velocity changes and level, pan and mute changes ramp
  instead of stepping, so repeated and stolen notes start without a click.
- Most filtered factory presets, including every Pico2Seq voice, use the Moog
  ladder filter.
- The Rhythm Sequencer's pitch controls are labelled Sample & Hold.

[Unreleased]: https://github.com/IC-Alchemy/Alembic_MIDI2_Synth/commits/main
