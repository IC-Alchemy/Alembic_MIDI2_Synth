# Building the Windows MIDI Services backend against the locked Preview 15 API

The Windows app always contains both MIDI backends. At run time it tries
Windows MIDI Services first and falls back to WinMM, so one executable serves
every Windows version. What a build needs is the `Windows.Devices.Midi2`
metadata (.winmd) at configure time; without it `src/win/midi_wms.cpp`
compiles to a stub and the build is WinMM-only, exactly as the MinGW release
builds are today.

Microsoft locked the `Windows.Devices.Midi2` API and its ABI in the
**inbox-preview-15** release of microsoft/MIDI (December 4, 2026) and ships
the developer package as the NuGet package `Windows.Devices.Midi2`
**0.99.107-preview.15**. That package, not the copy of the DLL the Tools
installer drops next to Microsoft's own apps, is what Microsoft tells
developers to build against. Preview 17 (December 14, 2026) changed nothing
for developers: keep using the Preview 15 package.

## Get the package

Download `Windows.Devices.Midi2.0.99.107-preview.15.nupkg` from the
microsoft/MIDI **inbox-preview-15** release and unzip it (a .nupkg is a zip).
Inside:

- `ref/native/Windows.Devices.Midi2.winmd` - the metadata to build against.
- `runtimes/win-x64/native/Windows.Devices.Midi2.dll` - the app-local API
  runtime (see "Running it" below).

## Configure and build

Use the existing Windows build (Visual Studio 2022 or newer, x64 C++ tools;
`scripts/build-alembic.ps1` drives clang-cl + Ninja). CMake finds the
metadata in this order:

1. `-DALEMBIC_MIDI2_WINMD=<path to Windows.Devices.Midi2.winmd>` - point it
   at the unzipped package's `ref/native` file to be explicit.
2. The same package restored into the NuGet global packages folder
   (`%NUGET_PACKAGES%` or `%USERPROFILE%\.nuget\packages`), at
   `windows.devices.midi2\0.99.107-preview.15\ref\native\`.
3. `C:/Program Files/Windows MIDI Services/Desktop App SDK Runtime`, as
   before. If that folder only holds the legacy
   `Microsoft.Windows.Devices.Midi2.winmd`, the build uses the legacy App SDK
   namespace instead - note Microsoft is dropping that namespace entirely in
   2027 and never supported it for redistribution.

A successful configure prints:

```
Alembic: Windows MIDI Services backend ENABLED (Windows.Devices.Midi2)
```

Anything else and the build is WinMM-only. The C++/WinRT projection is
generated at configure time by the Windows SDK's `cppwinrt.exe`, as before.

## Running it

The backend only activates on **Windows 11 25H2 (build 26200) or later**;
the app checks the build number, asks the MIDI service to confirm it is
available, and uses WinMM everywhere else (Windows 10, 24H2, or a PC the
owner has switched to Legacy API mode). Set `ALEMBIC_FORCE_WINMM=1` to skip
Windows MIDI Services while testing.

One deployment detail: on a 25H2 PC where the API is not registered in-box
yet (Microsoft rolls the in-box API out during 2027), activation needs the
app-local `Windows.Devices.Midi2.dll` next to `Alembic.exe`. Pass
`-DALEMBIC_MIDI2_RUNTIME_DLL=<path to runtimes\win-x64\native\Windows.Devices.Midi2.dll>`
and the build copies it next to the executable. Leave it unset on a dev
machine that has the Desktop App SDK Runtime installed. The status line in
the app says "system API" or "app-local API" so you can tell which one a run
is using.

## Status of this spike

The CMake changes are untested on Windows: they were written and reviewed
off-platform and have not been compile-verified. The first Windows configure
with the Preview 15 package is the real test - expect the possibility of
small fixes in `src/win/midi_wms.cpp`, which has never been compiled (every
CI and release build so far is WinMM-only). Nothing about the WinMM path
changes either way.
