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
- Patch cables run in straight, right-angled lines with small rounded corners
  instead of loose curves: forward cables jog in the gutter between cards,
  feedback cables go round their cards, and runs prefer gaps clear of other
  cards. Tidy scores layouts on the same routes.
- Patch cables lie behind the module cards, so a click on a card always goes
  to the card. Amount knobs appear only on sockets that have something
  plugged in, plugged sockets glow in their cable's colour, and each knob
  shows its value as an arc out of 0%.
- An oscillator (any audio output) plugged into a modulation input now
  moves it. It used to be averaged over each 32-sample block, which cancels
  an audio-rate waveform; it is now followed every 4 samples.

### Removed
- Every factory preset except Funk Clav, Echo Pluck, Tape Memory and the
  eight Launchpad pressure pads, which are now presets 001 to 011. The
  original set (First Light to Performer, Ladder Squelch), the Pico2Seq
  voices, the combo and ensemble presets and the Future Bass bank are gone.
  User presets are unaffected; a saved setting that names a removed preset
  starts on Funk Clav. Wire-drop module suggestions are learned from the
  smaller set.

[Unreleased]: https://github.com/IC-Alchemy/Alembic_MIDI2_Synth/commits/main
