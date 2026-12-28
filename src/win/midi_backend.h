#pragma once
// Backend interface shared by midi_io.cpp, midi_wms.cpp and midi_winmm.cpp.

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "host/midi_link.h"
#include "win/midi_io.h"

namespace alembic::win::midi_detail {

// Once `active` is cleared (under the dispatcher lock) no more packets from that
// connection reach the sink, even if a callback is already in flight.
struct ConnectionGate {
  std::atomic<bool> active{true};
  std::atomic<bool> lost{false};  // Windows reported the device disconnected
  HeldNotes held;                 // guarded by the dispatcher lock
};

// Serialises sink calls (callbacks from several endpoints race otherwise).
// Shared-owned by connection callbacks so a late callback never touches freed memory.
class Dispatcher {
 public:
  explicit Dispatcher(MidiIo::Sink sink) : sink_(std::move(sink)) {}
  void ump(const Ump& p, ConnectionGate& gate) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!gate.active.load(std::memory_order_relaxed)) return;
    gate.held.feed(p);
    if (sink_.ump) sink_.ump(p);
  }
  void sysex(uint16_t source, const uint8_t* data, size_t size, const ConnectionGate& gate) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (gate.active.load(std::memory_order_relaxed) && sink_.sysex) sink_.sysex(source, data, size);
  }
  // Also releases the notes the connection still held: their note offs can't arrive any more.
  void deactivate(ConnectionGate& gate, uint16_t source) {
    std::lock_guard<std::mutex> lock(mutex_);
    gate.active.store(false, std::memory_order_relaxed);
    gate.held.release(source, [this](const Ump& p) {
      if (sink_.release) sink_.release(p);
    });
  }

 private:
  std::mutex mutex_;
  MidiIo::Sink sink_;
};

// Endpoint id -> Ump::source (never reused within a run).
class SourceRegistry {
 public:
  uint16_t indexFor(const std::wstring& id, const std::wstring& name) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = byId_.find(id);
    if (it != byId_.end()) {
      names_[it->second] = name;
      return it->second;
    }
    const auto idx = uint16_t(names_.size());
    byId_.emplace(id, idx);
    names_.push_back(name);
    return idx;
  }
  bool name(uint16_t idx, std::wstring* out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (idx >= names_.size()) return false;
    *out = names_[idx];
    return true;
  }

 private:
  mutable std::mutex mutex_;
  std::map<std::wstring, uint16_t> byId_;
  std::vector<std::wstring> names_;
};

class Backend {
 public:
  virtual ~Backend() = default;
  virtual std::wstring name() const = 0;
  virtual bool usesUmp() const = 0;
  virtual std::vector<MidiEndpoint> endpoints() = 0;
  // The inputs open now: id, name and source only.
  virtual std::vector<MidiEndpoint> opened() = 0;
  virtual bool open(const std::wstring& id, std::wstring* error) = 0;
  virtual void closeAll() = 0;
  // See MidiIo::maintain. Backends that can't reconnect never report a change.
  virtual bool maintain(MidiLinkChange*) { return false; }
  virtual bool serviceRunning() const { return true; }
  virtual bool sendSysEx(uint16_t source, uint8_t group, const uint8_t* payload, size_t size,
                         std::wstring* error) = 0;
};

std::unique_ptr<Backend> createWmsBackend(std::shared_ptr<Dispatcher>, std::shared_ptr<SourceRegistry>,
                                          std::wstring* status);
std::unique_ptr<Backend> createWinmmBackend(std::shared_ptr<Dispatcher>, std::shared_ptr<SourceRegistry>,
                                            std::wstring* status);

}  // namespace alembic::win::midi_detail
