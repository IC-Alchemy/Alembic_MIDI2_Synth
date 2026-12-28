# Changelog

All notable changes to Alembic are listed here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and version numbers
follow [Semantic Versioning](https://semver.org/). Any release may change
the patch format or MIDI-CI resources.

## [Unreleased]

### Added
- Any MIDI 2.0 per-note controller, and per-note bend, can be assigned in Play's
  Expression Routing like Aftertouch. A **Per-note MIDI 2.0** group lists what the
  keyboard has sent; **Add controller** lists any other by number. Per-note values
  sent up to 100 ms before a note, timbre included, now start with it instead of
  being lost.
- MIDI inputs reconnect by themselves (Windows MIDI Services): after a device
  is unplugged and returns, and after Windows' MIDI service restarts, which
  used to leave Alembic silent with the input still listed. The MIDI menu says
  when the chosen input isn't connected, and notes held by a lost input are
  released.
- 16 DSP Recipes presets follow the existing 42 default programs.

### Fixed
- Ceramic Tines was close to silent; its string is now struck by a short pulse.
- Dual and Bare Bones leads are 1 dB louder, and Tidal Engine and Paper Satellites
  about 1 dB louder, making up level lost to the new factory reverb and slope.
- Patches saved by old versions keep the space between stacked ADSR modules.

## [1.0.0] - 2026-12-17

First full release, promoted from 0.8.0. No functional changes.

### Added
- Portable Windows build published on GitHub Releases: a zip containing
  Alembic.exe, no installer. Windows MIDI goes through WinMM; native
  Windows MIDI Services is not supported yet.

## [0.8.0] - 2026-12-13

First public release. Everything so far.

### Added
- Step sequencer and arpeggiator for every part, after Pico2Seq's polymetric
  sequencer. Nine lanes (Gate, Note, Velocity, Octave, Filter and Mod A-D)
  each loop on their own length, loop start and clock divide, so phrase and
  tone drift in and out of phase. Notes follow the intonation's scale; keys
  can play, transpose the sequence, or trigger it from its first step while
  held. Arpeggiator mode takes the part's keys and plays Pico2Seq's 15
  patterns over 1-4 octaves with latch, a Euclidean rhythm, accent, chance
  and ratchets, while the Velocity, Octave, Filter and Mod lanes keep
  stepping under it. Steps lock to the internal clock or MIDI clock.
- Step Lanes module (`seq.lanes`): the Filter lane (bipolar) and Mod A-D as
  modulation sources. Per voice it holds the step that started the note;
  global, it follows the lanes as they step.
- Sequencer page (F4): mode, rate, swing, gate, keys, octave and transpose;
  the nine lanes with their lengths, starts, divides and playheads; the
  arpeggiator's settings; and one button that routes the Filter lane into
  the part's filters.
- Sequencer presets (55 to 57): Polymeter Acid, Arp Cascade and Euclid
  Glass. Patches store each part's sequencer under `sequencers` in the patch
  JSON.
- The Launchpad page reads X-SurfaceSettings: it shows the split mode and,
  when the Launchpad is split, both halves side by side, each with its
  channel, palette and play options.
- 24 Dual presets for a split Launchpad: a pressure pad on channel 1 that
  stays silent under light pressure and blooms into reverb and echo, and a
  plucked Karplus-Strong lead through the Moog ladder on channel 2. Each
  lead answers velocity in its own way.
- 8 Mono Leads (three band-limited oscillators into the Moog ladder) and 8
  dry Keys & Poly presets.
- Presets can carry a key (`key` in the patch JSON: tonic and scale).
  Loading one sets the intonation, and the linked Launchpad gets it.
- Show archived on the Presets page, saved in `settings.json`.

### Changed
- Factory presets set Note In's new **Pressure curve** to Firm (pressure
  squared), so the top of the aftertouch range takes a harder press: half
  pressure plays as a quarter, 90% as 81%. Pads still start to sound at a
  quarter of the physical pressure. User patches stay Linear.
- Pad-like presets and Poly Stab use detuned B-spline saws instead of the
  supersaw, and less noise.
- The Dual presets are rebalanced so the lead stays audible over the pad at
  four notes and full pressure: pads are quieter and leads much louder. The
  Koto, Sitar and Harp leads now pluck with a filtered burst; the impulse and
  pulse plucks left almost no sound in the string.
- Factory reverbs and delays are quieter (wet level 75%), with shorter reverb
  tails and fewer delay repeats (85%).
- The default preset list is now the 24 Duals, the Mono Leads, Keys & Poly,
  the pads and the Sequencer presets (57 presets). The other factory presets are archived and
  listed only with Show archived, so program numbers changed.
- Every default preset sets heavy aftertouch smoothing and response on the
  Launchpad, and a key rotating through Mixolydian, Dorian and Lydian
  Dominant. Non-pad sounds use Two-stage velocity with the Hard curve.
- The Dual presets have no noise oscillators, and less reverb and delay.
- Scales sent to or read from the Launchpad are matched by name, since the
  firmware's scale list no longer lines up with Alembic's by number.
- Patches can carry Launchpad settings (`launchpad` in the patch JSON). With
  Link to Launchpad on, loading such a patch sends them to the linked
  Launchpad over MIDI-CI in small partial Sets, skipping members the device
  doesn't list. The Dual presets use this to set the split, both channels and
  each half's velocity and aftertouch.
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
- Polyphonic modular engine with 70 patchable rpDSPx86 modules, per-voice and
  global modules, and feedback cables.
- Desktop Moog Ladder (`filt.moog`): a nonlinear transistor-ladder model
  with tanh in every stage, solved implicitly each step (no unit delay in
  the feedback), cascaded half-band 2x/4x/8x oversampling, and cutoff and
  resonance read every sample for audio-rate filter FM. The rpDSPx86 ladder
  (`filt.ladder`) is unchanged, so existing patches sound the same. New
  factory preset "Ladder Squelch" uses it.
- `filt.moog` Level parameter: a plain output gain (0..4, default 1) after
  the drive, which keeps the level steady above 1.

### Changed
- Factory presets that used the rpDSPx86 ladder now use the Desktop Moog Ladder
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

- The preset catalog no longer has a Voices column.

[Unreleased]: https://github.com/IC-Alchemy/Alembic_MIDI2_Synth/commits/main
