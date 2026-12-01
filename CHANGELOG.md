# Changelog

All notable changes to Alembic are listed here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and version numbers
follow [Semantic Versioning](https://semver.org/). While the version starts
with 0, any release may change the patch format or MIDI-CI resources.

## [Unreleased]

Everything so far. The first release will be 0.1.0, the version in
`CMakeLists.txt`.

### Added
- Polyphonic modular engine with 70 patchable rpDSP modules, per-voice and
  global modules, and feedback cables.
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

[Unreleased]: https://github.com/IC-Alchemy/Alembic_MIDI2_Synth/commits/main
