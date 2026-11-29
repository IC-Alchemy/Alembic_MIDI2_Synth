# Contributing

Thanks for taking a look. Alembic has one maintainer, so the process is
light. Reports from people running it on real Windows machines with real
MIDI hardware are the most useful thing you can send, because that's the
part tested least.

## Reporting a bug

Use the bug report form. Please include:

- the Alembic version (Release or commit) and how you built it,
- Windows version, and whether you have Windows MIDI Services installed,
- your audio device and MIDI devices,
- the preset, or your patch file if it's your own (Ctrl+S saves one),
- what you expected and what happened.

Questions, patches you're proud of and ideas go in
[Discussions](https://github.com/IC-Alchemy/Alembic_MIDI2_Synth/discussions).

## Building and testing

See [Build](README.md#build). Before you open a pull request:

```sh
scripts/build-linux.sh           # release build and all unit tests
scripts/build-linux.sh --asan    # if you touched the engine or MIDI-CI
scripts/build-linux.sh --tsan    # if you touched anything shared between threads
```

CI builds on Linux, with MinGW and with MSVC, and runs the tests on every
pull request. The interop tests in [tests/README.md](tests/README.md) are
optional.

## Pull requests

- Keep each pull request to one change, and branch from `main`.
- Write commit subjects in the imperative, under about 72 characters
  ("Add a wavefolder module", not "added wavefolder"). Use the body to say why.
- Add or update tests in `tests/` for behaviour you change. New modules need
  to pass the finite-output and parameter-extreme checks in
  `test_modules.cpp`.
- Note user-visible changes under `[Unreleased]` in [CHANGELOG.md](CHANGELOG.md).
- Don't edit files under `third_party/`. They're vendored from upstream.

## Code style

C++17 for everything outside `src/win` (C++20 under MSVC). Match the file
you're editing. Nothing on the audio thread may allocate, lock or wait;
`docs/design.md` says which thread owns what.

## License

By contributing you agree that your work is released under this project's
[GPL v3.0 license](LICENSE).
