#pragma once
// The Monitor page: MIDI2Sound's MIDI monitor and live-state panels, ported to
// Alembic's UI and fed by Alembic's own input.
//
//   MIDI MONITOR  a virtualised list over the last 20,000 packets: time, delta,
//                 source, type, group, channel, decoded fields and raw words;
//                 category filters, pause, clear and auto-scroll.
//   LIVE STATE    statistics, group / channel activity, the engine's voice
//                 lanes (note, velocity, two envelopes, pressure, filter
//                 cutoff), per-channel pitch bend and channel pressure, the
//                 last value of each controller, and the master output scope
//                 with peak meters.
//
// Control thread only. Packets arrive through Instrument::monitorTap(), which
// MIDI callbacks fill without locks; update() drains it every frame, whether
// or not the page is showing, so the statistics and the log stay complete.
//
// REC writes every incoming packet to a CSV file in the Logs folder through
// Instrument::midiLog() (its own lock-free queue and writer thread, so a busy
// or blocked window loses nothing). EXPORT saves the packets the list shows
// now (current filters, up to 20,000) to a CSV file the user picks.

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/midi_monitor.h"
#include "win/ui.h"

namespace alembic {
class Instrument;
}

namespace alembic::win {

class MonitorView {
 public:
  struct Hooks {
    std::function<std::wstring(uint16_t)> sourceName;  // thread-safe: the log's writer thread uses it too
    std::function<void(std::wstring, double)> say;     // toast
    std::filesystem::path logsDir;                     // where REC writes (empty: no REC)
  };
  MonitorView(ui::Ui& ui, Instrument& inst, Hooks hooks);
  ~MonitorView();  // stops a running REC

  // Every frame: drain the tap and refresh rates and meters.
  void update();
  void draw(ui::Rect r);

  monitor::Monitor& model() { return m_; }

  // REC: start or stop logging to a new file in logsDir.
  void toggleRecording();
  // EXPORT: the button asks; the window shows the save dialog after the frame
  // (the picker is modal) and calls exportTo with the chosen file.
  bool takeExportRequest() { return std::exchange(exportRequested_, false); }
  bool exportTo(const std::filesystem::path& file, std::wstring* error);
  // "midi_export_20261130_182107.csv"
  static std::wstring exportFileName();

 private:
  struct RowText {
    std::wstring cells[8];  // time, delta, source, type, group, channel, decoded, raw
    ui::ComPtr<IDWriteTextLayout> lay[8];
    float layW[8] = {};
    uint64_t frame = 0;
  };

  void drawLog(ui::Rect r);
  void drawLive(ui::Rect r);
  void statsColumn(ui::Rect r);
  void ledRow(ui::Rect r, std::wstring_view label, const double* flash, ui::Color c, bool zeroBased);
  void voiceTable(ui::Rect r);
  void channelMeters(ui::Rect r);
  void ccTable(ui::Rect r);
  void scopeAndPeaks(ui::Rect r);

  RowText& rowText(const monitor::Entry& e);
  const std::wstring& sourceName(uint16_t s);

  std::function<std::string(uint16_t)> logNames() const;

  ui::Ui& ui;
  ui::Gfx& gfx;
  Instrument& inst;
  Hooks hooks_;
  bool exportRequested_ = false;
  double recStart_ = 0;
  monitor::Monitor m_;
  uint64_t timeBase_ = 0;  // µs; the time column counts from here
  uint64_t frame_ = 0;
  float dragTop0_ = 0;

  std::unordered_map<uint64_t, RowText> rowCache_;
  std::unordered_map<uint16_t, std::wstring> srcNames_;
  double srcNamesTime_ = -100;

  // Output meters (dB with hold) and the scope.
  float peakL_ = 0, peakR_ = 0, holdL_ = 0, holdR_ = 0;
  double holdTL_ = 0, holdTR_ = 0;
  std::array<float, 2048> scopeBuf_{};
  std::array<float, 600> scope_{};
};

}  // namespace alembic::win
