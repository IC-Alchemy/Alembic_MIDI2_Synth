# Pico2Seq tuning library

`tuning/` and `scales/` are copied unchanged from IC-Alchemy's Pico2Seq
(`src/pico2seq-core/tuning` and `src/pico2seq-core/scales`, commit cdd5854,
2026-11-24), MIT licence (`LICENSE`).

Alembic uses them for the tuning library (29 tunings: equal divisions, just,
historical temperaments, Indian and xenharmonic), the pitch of every degree,
and which scales each tuning offers. `core/intonation.h` adds the scale
numbering the Launchpad Pro MIDI 2.0 firmware uses, so the two can share a
setting over MIDI-CI.

To update, copy the same files again and run the tests: `test_intonation`
checks Alembic's scale table against these rows.
