#pragma once
// The Alembic window: Win32 + Direct2D, display-paced, immediate-mode UI over
// the Instrument. Layout (DIPs):
//
//   +------------------------------------------------------------------+
//   | top bar: preset, voice mode, MIDI, audio, meters, profiles, panic |
//   | pages: Play Expression Mod FX Launchpad MIDI-CI | Patch           |
//   +------------------------------------------------------------------+
//   | the page (front_panel.h), or on Patch:                            |
//   |   module palette | node canvas (cards, cables, routes) | inspector |
//   +------------------------------------------------------------------+
//   | 32 macro knobs (four hardware pages of eight)                     |
//   | on-screen MPE keyboard                                            |
//   +------------------------------------------------------------------+
//
// The window runs on the control thread: it calls Instrument::tick() every
// frame, which is also where MIDI-CI replies are sent.

#include <filesystem>
#include <functional>
#include <memory>
#include <string>

#include "win/win_common.h"

namespace alembic {
class Instrument;
class MidiClipPlayer;
}

namespace alembic::win {

class MidiIo;
class AudioOut;

struct AppServices {
  Instrument* inst = nullptr;
  MidiIo* midi = nullptr;   // may be null (no MIDI)
  AudioOut* audio = nullptr;  // may be null (no audio)
  MidiClipPlayer* clip = nullptr;
  // Where finished takes are saved (%APPDATA%\Alembic\Recordings).
  std::filesystem::path recordingsDir;
  // Switch devices; main stops/starts audio and saves the choice.
  std::function<bool(const std::wstring& id, std::wstring* error)> switchAudio;
  std::function<bool(const std::wstring& id, std::wstring* error)> switchMidi;
  std::wstring audioId, midiId;   // current selection ("" = default / all inputs)
  std::wstring startupMessage;    // shown as a toast once (backend, errors)
  // No audio device: the window renders the engine itself, one block per
  // frame (screenshot mode, or when the audio device failed to open).
  bool offlineAudio = false;
};

// Verification hook: draw N frames and save a PNG (see README).
struct UiTestOptions {
  std::wstring screenshotPath;
  int frames = 20;
  int width = 1600, height = 960;
  std::string select;  // module id to select
  int tab = 0;         // inspector on the Patch page: 0 Module, 1 Patch, 2 MIDI-CI
  int page = -1;       // FrontPanel::Page (-1: the default, Play)
  bool playChord = false;
};

class AppWindow {
 public:
  explicit AppWindow(AppServices services);
  ~AppWindow();
  AppWindow(const AppWindow&) = delete;
  AppWindow& operator=(const AppWindow&) = delete;

  bool create(HINSTANCE instance, int showCommand, const UiTestOptions& test, const std::wstring& clipPath);
  int run();  // message loop; returns the exit code

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace alembic::win
