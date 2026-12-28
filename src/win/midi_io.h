#pragma once
// MIDI in and out for the app: Windows MIDI Services (native UMP / MIDI 2.0)
// when its SDK runtime is installed, WinMM (MIDI 1.0) otherwise.
//
// Shape taken from MIDI2Sound's MidiInput, with one change of direction: both
// backends can answer MIDI-CI. Windows MIDI Services sends SysEx7 UMP on the
// same bidirectional connection; WinMM pairs each input with the output port
// of the same device and sends F0 .. F7.

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "core/ump.h"

namespace alembic::win {

struct MidiEndpoint {
  std::wstring id;         // backend id (endpoint device id, or "winmm:<n>")
  std::wstring name;
  std::wstring transport;  // "USB/KS", "Loopback", "WinMM", ...
  bool nativeUmp = false;  // speaks MIDI 2.0 protocol natively
  bool canSend = false;    // MIDI-CI replies can go back to it
  uint16_t source = 0;     // Ump::source for its packets
  bool loopback = false;

  bool canDiscover(const std::wstring& selected) const {
    return canSend && (selected.empty() ? !loopback : id == selected);
  }
};

// What MidiIo::maintain did since it last reported a change.
struct MidiLinkChange {
  bool serviceRestarted = false;  // Windows' MIDI service came back: every input was opened again
  std::vector<uint16_t> closed;   // Ump::source of each connection that ended
};

class MidiIo {
 public:
  struct Sink {
    // Every UMP (channel voice, system, and SysEx7 from Windows MIDI Services).
    // Calls are serialised but come from backend threads; keep them short.
    std::function<void(const Ump&)> ump;
    // A complete MIDI 1.0 SysEx (F0 .. F7) from WinMM.
    std::function<void(uint16_t source, const uint8_t* data, size_t size)> sysex;
    // Note offs (and pedal ups) for what an input held when its connection
    // ended. Not sent by the device.
    std::function<void(const Ump&)> release;
  };

  MidiIo();
  ~MidiIo();

  // Windows MIDI Services first, WinMM if that is unavailable (or the
  // environment variable ALEMBIC_FORCE_WINMM=1 is set).
  bool initialize(Sink sink, std::wstring* status);
  std::wstring backendName() const;
  bool usesUmp() const;

  std::vector<MidiEndpoint> endpoints();
  // "" opens every input. Closes what was open first.
  bool open(const std::wstring& id, std::wstring* error);
  void closeAll();
  // Keeps the inputs chosen with open() connected: a device that comes back, or
  // a restart of Windows' MIDI service, reconnects by itself. Call every frame
  // from the control thread; the work runs in the background about once a
  // second. True when the open inputs changed since the last true. Windows MIDI
  // Services only: WinMM inputs have to be chosen again.
  bool maintain(MidiLinkChange* change);
  // False while Windows' MIDI service is stopped (nothing can arrive).
  bool serviceRunning() const;
  // The inputs open now as Instrument::setInputSources wants them: UTF-8 name, Ump::source.
  std::vector<std::pair<std::string, uint16_t>> openSources();
  std::wstring sourceName(uint16_t source) const;

  // Sends one MIDI-CI payload (7E .. without F0/F7) back to the endpoint that
  // `source` packets arrive from. Control thread only; may block briefly.
  bool sendSysEx(uint16_t source, uint8_t group, const uint8_t* payload, size_t size, std::wstring* error);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace alembic::win
