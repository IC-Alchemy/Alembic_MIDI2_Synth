# Microsoft MIDI-CI message code (vendored)

`MidiCiMessage.h` is copied unmodified from
[microsoft/MIDI](https://github.com/microsoft/MIDI) `src/in-box/Inc/`, at commit
`183460a604e82f4ec47cba2b213d970710b4d999` (the same file MIDI2Sound vendors). It is MIT
licensed; see `LICENSE`.

It is an allocation-free parser and set of message builders. Alembic includes it through
`src/ci/ms_midici.h`, which supplies `<sal.h>` (or empty stand-ins off Windows) and silences
its warnings. Microsoft's transport-free responder (`MidiCiResponder.h`) is not used:
Alembic's own `ci::Responder` handles Profiles and Property Exchange, which that responder
does not.

To update, copy the header from a newer commit, update the hash above and run the tests;
`tests/test_ci.cpp` parses every message Alembic sends with this parser.
