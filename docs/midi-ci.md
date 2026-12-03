# MIDI-CI in Alembic

## Responder

| | |
|---|---|
| Identity | SysEx ID `7D 00 00` (non-commercial), family `0002`, model `0001`, product instance "Alembic" |
| Categories | Profile Configuration and Property Exchange (0x0C), max SysEx 4096 |
| Profiles | `7D 00 00 41 01` MPE lower zone (off by default), `.. 41 02` hardware macro knobs (on), `.. 41 03` follow MIDI clock (on). UI toggles and Set Profile messages update the same state and notify peers |
| Property Exchange | `ResourceList`, `DeviceInfo`, `ChannelList`, `ProgramList` (paginated), `ChCtrlList`, `X-ModuleList` (paginated), `X-Patch` (get/set, subscribable, full updates), `X-ParamValues` (get/set, subscribable, partial updates) |
| Transport | Windows MIDI Services: SysEx7 UMP over the same bidirectional connection. WinMM: `F0..F7` on output ports paired by name with input ports, so CI also works over MIDI 1.0 |

Format 2 MUID, format 1 still accepted. Property Exchange is v1.2 ASCII JSON. Flow control or other encodings get 406 or 415. Large replies are chunked, and unknown messages get a NAK.

## Initiator

The initiator (`src/ci/ci_initiator.h`) does Get, Set and Subscribe. On a device with `X-ScaleSettings` and `X-PlayOptions`, like the Launchpad firmware, it builds controls from each resource's schema, so new firmware settings show up without an Alembic update. Firmware with intonation adds `tuning`, `a4Tenths` and `X-TuningList`. While linked, tuning, root, A4 and scale go out in one Set so the device never holds a mismatched pair.

## Macro knobs

**View bank** picks which eight macros are shown. **MIDI knobs** picks the bank driven by CC 16 to 23 when the macro profile is on. **Follow** shows whichever bank MIDI is driving. CC 24 advances the bank, and knobs use pickup.

Click or adjust a macro knob on screen to select it. A light outline marks the selection. Hardware
controllers can Get the read-only `X-MacroFocus` resource to bind that knob. The JSON body contains
`{"macro": N}` with a macro number from 1 to 32, or 0 before a knob is selected. Incoming MIDI
and Property Exchange edits to macro values leave the selection alone.

## Network MIDI 2.0

On a Windows MIDI Services build with Network MIDI 2.0, connect a peer in Network MIDI Setup and pick its endpoint in the MIDI menu. To test, play across it, then use Find devices and read its ResourceList. See [Windows Network MIDI 2.0 transport](https://microsoft.github.io/MIDI/kb/network-midi2-transport/).

## Relative controllers

Relative registered and assignable messages nudge the matching absolute controller, clamped at the ends. Recordings store the resolved values, so a take replays the same way every time. See the [MIDI Association guidance](https://midi.org/midi-2-0-protocol-using-relative-registered-assignable-controls).

## Tuning

12-tone tunings keep key names. Other tunings map consecutive keys to consecutive degrees from MIDI note 60 plus the tonic. MIDI 2.0 notes with an explicit pitch keep it. Turning on the Launchpad link pushes Alembic's settings to the device, and after that changes sync both ways. A patch can also carry Launchpad settings (`launchpad` in the patch JSON, an object of `X-SurfaceSettings` and `X-PlayOptions` members). While linked, Alembic sends them when the patch loads, when the link turns on and when a Launchpad appears, as partial Sets of at most about 200 bytes, the surface first. Members or enum values missing from the device's schema are skipped.
