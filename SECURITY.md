# Security

Alembic reads patch and preset JSON, MIDI files, and MIDI-CI messages from
any device on a MIDI port, so the main risks are malformed input that crashes
the app or corrupts memory.

## Reporting a problem

Please don't open a public issue for a security problem. Use
[private vulnerability reporting](https://github.com/IC-Alchemy/Alembic_MIDI2_Synth/security/advisories/new)
on this repository instead. It reaches the maintainer only.

## Supported versions

Only the latest release gets fixes.

## Checking a download

Each release lists the SHA-256 of its zip in `SHA256SUMS.txt`. Only run
builds downloaded from this repository's Releases page.
