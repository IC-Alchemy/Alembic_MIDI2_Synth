// Alembic for Windows: wires the Instrument to WASAPI, Windows MIDI Services
// (or WinMM) and the editor window.
//
//   Alembic.exe                       normal start (last devices and preset)
//   Alembic.exe --no-audio --no-midi  editor only (the window renders the engine)
//   Alembic.exe --screenshot ui.png [--size 1600x960] [--frames 20]
//               [--preset "Opal Strata"] [--add-preset "Tape Memory"]... [--select vcf]
//               [--tab module|patch|ci] [--chord]
//               [--page play|sequencer|intonation|launchpad|ci|monitor|patch|clip|presets]
//   Alembic.exe --clip performance.midi2
//   Alembic.exe song.mid              (.mid, .midi or .midi2 opens in Clip Player)
//
// Settings (devices, preset, intonation) live in %APPDATA%\Alembic\settings.json, user presets in
// %APPDATA%\Alembic\Presets, Monitor page MIDI logs in %APPDATA%\Alembic\Logs.

#include "win/win_common.h"  // windows.h first

#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

#include "core/midi_clip_player.h"
#include "host/instrument.h"
#include "win/app_window.h"
#include "win/audio_out.h"
#include "win/midi_io.h"

using namespace alembic;
using namespace alembic::win;

namespace {

std::filesystem::path appDataDir() {
  PWSTR path = nullptr;
  std::filesystem::path dir;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, KF_FLAG_CREATE, nullptr, &path))) dir = path;
  if (path) CoTaskMemFree(path);
  if (dir.empty()) dir = std::filesystem::temp_directory_path();
  return dir / L"Alembic";
}

bool isMidiFileArg(const std::wstring& arg) {
  const std::wstring ext = std::filesystem::path(arg).extension().wstring();
  return _wcsicmp(ext.c_str(), L".midi2") == 0 || _wcsicmp(ext.c_str(), L".mid") == 0 ||
         _wcsicmp(ext.c_str(), L".midi") == 0;
}

struct Settings {
  std::wstring audioId, midiId;
  std::string preset;
  intonation::Setting intonation;
  bool intonationLink = true;
  bool showArchivedPresets = false;

  static Settings load(const std::filesystem::path& file) {
    Settings s;
    std::ifstream f(file, std::ios::binary);
    if (!f) return s;
    std::stringstream ss;
    ss << f.rdbuf();
    const Json j = Json::parse(ss.str());
    s.audioId = widen(j["audio"].asString());
    s.midiId = widen(j["midi"].asString());
    s.preset = j["preset"].asString();
    const Json& it = j["intonation"];
    if (it.isObject()) {
      s.intonation.tuningId = it["tuning"].asInt(0);
      s.intonation.tonic = it["tonic"].asInt(0);
      s.intonation.a4Tenths = it["a4Tenths"].asInt(intonation::kA4Default);
      s.intonation.scale = it["scale"].asInt(0);
      s.intonationLink = it["link"].asBool(true);
    }
    s.showArchivedPresets = j["showArchivedPresets"].asBool(false);
    return s;
  }

  void save(const std::filesystem::path& file) const {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    Json j = Json::object();
    j.set("audio", narrow(audioId));
    j.set("midi", narrow(midiId));
    j.set("preset", preset);
    Json it = Json::object();
    it.set("tuning", intonation.tuningId);
    it.set("tonic", intonation.tonic);
    it.set("a4Tenths", intonation.a4Tenths);
    it.set("scale", intonation.scale);
    it.set("link", intonationLink);
    j.set("intonation", it);
    j.set("showArchivedPresets", showArchivedPresets);
    std::ofstream f(file, std::ios::binary | std::ios::trunc);
    f << j.dump(true);
  }
};

// Audio thread: the engine renders planar stereo; the device wants interleaved.
struct Renderer {
  Instrument* inst = nullptr;
  MidiClipPlayer* clip = nullptr;
  std::vector<float> l, r;

  void render(float* out, int frames, int channels) {
    int done = 0;
    while (done < frames) {
      const int n = std::min<int>(frames - done, int(l.size()));
      inst->engine().process(l.data(), r.data(), n, clip);
      float* o = out + size_t(done) * size_t(channels);
      for (int i = 0; i < n; ++i) {
        if (channels == 1) {
          o[i] = 0.5f * (l[size_t(i)] + r[size_t(i)]);
        } else {
          o[size_t(i) * size_t(channels)] = l[size_t(i)];
          o[size_t(i) * size_t(channels) + 1] = r[size_t(i)];
          for (int c = 2; c < channels; ++c) o[size_t(i) * size_t(channels) + size_t(c)] = 0;
        }
      }
      done += n;
    }
  }
};

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

  UiTestOptions test;
  bool noAudio = false, noMidi = false;
  std::string presetArg;
  std::vector<std::string> addPresetArgs;  // merged into the loaded preset, in order (top bar "+")
  std::wstring clipPath;
  {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; argv && i < argc; ++i) {
      const std::wstring a = argv[i];
      const bool more = i + 1 < argc;
      if (a == L"--screenshot" && more) {
        test.screenshotPath = argv[++i];
      } else if (a == L"--frames" && more) {
        test.frames = std::max(2, _wtoi(argv[++i]));
      } else if (a == L"--size" && more) {
        int w = 0, h = 0;
        if (swscanf(argv[++i], L"%dx%d", &w, &h) == 2 && w >= 640 && h >= 480) {
          test.width = w;
          test.height = h;
        }
      } else if (a == L"--preset" && more) {
        presetArg = narrow(argv[++i]);
      } else if (a == L"--add-preset" && more) {
        addPresetArgs.push_back(narrow(argv[++i]));
      } else if (a == L"--clip" && more) {
        clipPath = argv[++i];
      } else if (!a.empty() && a.front() != L'-' && isMidiFileArg(a)) {
        clipPath = a;
      } else if (a == L"--select" && more) {
        test.select = narrow(argv[++i]);
      } else if (a == L"--tab" && more) {
        const std::wstring t = argv[++i];
        test.tab = t == L"patch" ? 1 : (t == L"ci" ? 2 : 0);
      } else if (a == L"--page" && more) {
        test.page = argv[++i];
      } else if (a == L"--chord") {
        test.playChord = true;
      } else if (a == L"--no-audio") {
        noAudio = true;
      } else if (a == L"--no-midi") {
        noMidi = true;
      }
    }
    if (argv) LocalFree(argv);
  }
  const bool screenshot = !test.screenshotPath.empty();
  if (screenshot) noAudio = noMidi = true;

  const std::filesystem::path dir = appDataDir();
  const std::filesystem::path settingsFile = dir / L"settings.json";
  Settings settings = Settings::load(settingsFile);

  Instrument inst;
  inst.presets().loadUserFolder(dir / L"Presets");
  // The archived factory presets stay hidden unless the Presets page was set to show them.
  inst.setShowArchivedPresets(settings.showArchivedPresets);
  // Recording timestamps share the MIDI backends' QPC microsecond base.
  inst.setClock([] { return nowMicros(); });

  // ---- audio ----
  MidiClipPlayer clip;
  Renderer renderer;
  AudioOut audio;
  renderer.inst = &inst;
  renderer.clip = &clip;
  std::wstring startup;
  auto openAudio = [&](const std::wstring& id, std::wstring* error) -> bool {
    audio.stop();
    audio.close();
    std::wstring err;
    bool ok = audio.open(id, &err);
    if (!ok && !id.empty()) {
      // The saved device is gone: fall back to the default.
      ok = audio.open(L"", &err);
    }
    if (!ok) {
      inst.prepare(48000, 1024);
      if (clip.playing()) clip.seek(clip.position());
      if (error) *error = err;
      return false;
    }
    const int maxFrames = std::max(audio.maxFrames(), 256);
    inst.prepare(audio.sampleRate(), maxFrames);
    if (clip.playing()) clip.seek(clip.position());
    renderer.l.assign(size_t(maxFrames), 0.f);
    renderer.r.assign(size_t(maxFrames), 0.f);
    if (!audio.start([&](float* out, int frames, int channels) { renderer.render(out, frames, channels); }, &err)) {
      if (error) *error = err;
      return false;
    }
    return true;
  };
  if (noAudio) {
    inst.prepare(48000, 1024);
  } else {
    std::wstring err;
    if (!openAudio(settings.audioId, &err)) startup = L"Audio didn't start: " + err;
  }

  // ---- presets ----
  const std::string wantPreset = !presetArg.empty() ? presetArg : settings.preset;
  if (!wantPreset.empty()) {
    const int at = inst.presets().find(wantPreset);
    if (at >= 0) inst.loadProgram(at);
  }
  for (const auto& name : addPresetArgs) {
    const int at = inst.presets().find(name);
    if (at >= 0) inst.addPreset(at);
  }

  // ---- intonation (a linked Launchpad's own setting replaces it when it appears) ----
  inst.setIntonation(settings.intonation);
  inst.setIntonationLink(settings.intonationLink);

  // ---- MIDI ----
  MidiIo midi;
  bool midiOk = false;
  // Note Ins that name an input resolve against the ones open now (after every open).
  auto publishInputs = [&] { inst.setInputSources(midi.openSources()); };
  if (!noMidi) {
    MidiIo::Sink sink;
    sink.ump = [&](const Ump& u) { inst.receiveUmp(u); };
    sink.release = [&](const Ump& u) { inst.releaseUmp(u); };
    sink.sysex = [&](uint16_t source, const uint8_t* data, size_t size) { inst.receiveSysEx(source, 0, data, size); };
    std::wstring status;
    midiOk = midi.initialize(std::move(sink), &status);
    if (midiOk) {
      std::wstring err;
      if (!midi.open(settings.midiId, &err) && !settings.midiId.empty()) {
        settings.midiId.clear();
        midi.open(L"", &err);
      }
      publishInputs();
      // MIDI-CI replies go back out the endpoint the inquiry came from. tick()
      // runs on the window's thread, which is the thread sendSysEx expects.
      inst.setCiSend([&](uint16_t source, uint8_t group, const uint8_t* payload, size_t size) {
        midi.sendSysEx(source, group, payload, size, nullptr);
      });
      if (startup.empty()) startup = L"MIDI: " + midi.backendName();
    } else if (startup.empty()) {
      startup = L"No MIDI: " + status;
    }
  }

  // ---- window ----
  AppServices sv;
  sv.inst = &inst;
  sv.midi = midiOk ? &midi : nullptr;
  sv.audio = noAudio ? nullptr : &audio;
  sv.clip = &clip;
  sv.recordingsDir = dir / L"Recordings";
  sv.logsDir = dir / L"Logs";
  sv.offlineAudio = noAudio;
  sv.audioId = settings.audioId;
  sv.midiId = settings.midiId;
  sv.startupMessage = screenshot ? L"" : startup;
  sv.switchAudio = [&](const std::wstring& id, std::wstring* error) {
    const bool ok = openAudio(id, error);
    settings.audioId = id;
    settings.save(settingsFile);
    return ok;
  };
  sv.switchMidi = [&](const std::wstring& id, std::wstring* error) {
    for (const auto& e : midi.endpoints()) inst.forgetSource(e.source);
    const bool ok = midi.open(id, error);
    publishInputs();
    settings.midiId = id;
    settings.save(settingsFile);
    return ok;
  };

  AppWindow window(std::move(sv));
  if (!window.create(instance, showCommand, test, clipPath)) {
    MessageBoxW(nullptr, L"Alembic couldn't create its window (Direct2D unavailable?).", L"Alembic", MB_ICONERROR);
    return 1;
  }
  const int code = window.run();

  audio.stop();
  audio.close();
  if (midiOk) {
    midi.closeAll();
    publishInputs();
  }
  if (!screenshot) {
    const int prog = inst.program();
    if (prog >= 0 && prog < inst.presets().size()) settings.preset = inst.presets().at(prog).patch.name;
    settings.intonation = inst.intonation();
    settings.intonationLink = inst.intonationLinked();
    settings.showArchivedPresets = inst.presets().showArchived();
    settings.save(settingsFile);
  }
  return code;
}
