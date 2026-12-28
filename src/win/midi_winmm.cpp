// WinMM (MIDI 1.0) backend. Short messages are up-converted to UMP; SysEx is
// collected whole and handed over as bytes. Unlike MIDI2Sound's WinMM input,
// this one can also answer MIDI-CI: each input is paired with the output port
// of the same device (by name) and replies go out as F0 .. F7.
//
// The winmm callback only converts and dispatches; midiInAddBuffer (not allowed
// inside the callback) runs on a small recycler thread.

#include "win/win_common.h"

#include <mmsystem.h>

#include <algorithm>
#include <condition_variable>
#include <cwctype>
#include <deque>
#include <thread>

#include "win/midi_backend.h"

namespace alembic::win::midi_detail {

namespace {

constexpr int kSysExBuffers = 4;
constexpr DWORD kSysExBufferSize = 4096;
constexpr size_t kMaxSysEx = 1 << 20;

class Recycler;

struct Port {
  UINT deviceIndex = 0;
  HMIDIIN handle = nullptr;
  uint16_t source = 0;
  std::wstring name;
  std::shared_ptr<ConnectionGate> gate = std::make_shared<ConnectionGate>();
  std::shared_ptr<Dispatcher> dispatcher;
  Midi1ToUmp shortConv;
  std::vector<uint8_t> sysex;  // the SysEx being collected (callback thread only)
  bool sysexOverflow = false;
  MIDIHDR headers[kSysExBuffers] = {};
  std::unique_ptr<char[]> memory;
  bool closing = false;  // guarded by Recycler::processMutex
  Recycler* recycler = nullptr;
  // Paired output for MIDI-CI replies (control thread only).
  HMIDIOUT out = nullptr;
  bool outTried = false;
};

class Recycler {
 public:
  Recycler() : thread_([this] { loop(); }) {}
  ~Recycler() {
    {
      std::lock_guard<std::mutex> lock(queueMutex_);
      quit_ = true;
    }
    cv_.notify_all();
    thread_.join();
  }
  void push(Port* port, MIDIHDR* hdr) {
    {
      std::lock_guard<std::mutex> lock(queueMutex_);
      queue_.push_back({port, hdr});
    }
    cv_.notify_one();
  }
  void markClosing(Port* port) {
    std::lock_guard<std::mutex> lock(processMutex_);
    port->closing = true;
  }
  void purge(Port* port) {
    std::lock_guard<std::mutex> plock(processMutex_);
    std::lock_guard<std::mutex> qlock(queueMutex_);
    for (auto it = queue_.begin(); it != queue_.end();) {
      if (it->port == port) it = queue_.erase(it);
      else ++it;
    }
  }

 private:
  struct Item {
    Port* port;
    MIDIHDR* hdr;
  };
  void loop() {
    for (;;) {
      std::unique_lock<std::mutex> plock(processMutex_);
      Item item{};
      {
        std::unique_lock<std::mutex> qlock(queueMutex_);
        if (queue_.empty()) {
          plock.unlock();
          cv_.wait(qlock, [this] { return quit_ || !queue_.empty(); });
          if (quit_ && queue_.empty()) return;
          qlock.unlock();
          continue;
        }
        item = queue_.front();
        queue_.pop_front();
      }
      if (!item.port->closing) {
        item.hdr->dwBytesRecorded = 0;
        midiInAddBuffer(item.port->handle, item.hdr, sizeof(MIDIHDR));
      }
    }
  }
  std::mutex processMutex_, queueMutex_;
  std::condition_variable cv_;
  std::deque<Item> queue_;
  bool quit_ = false;
  std::thread thread_;
};

int dataBytes(uint8_t status) {
  if (status < 0x80) return -1;
  if (status < 0xF0) return (status & 0xF0) == 0xC0 || (status & 0xF0) == 0xD0 ? 1 : 2;
  switch (status) {
    case 0xF1: case 0xF3: return 1;
    case 0xF2: return 2;
    case 0xF6: return 0;
    default: return -1;
  }
}

void feedSysEx(Port& port, const uint8_t* data, size_t size) {
  for (size_t i = 0; i < size; ++i) {
    const uint8_t b = data[i];
    if (b == 0xF0) {
      port.sysex.clear();
      port.sysexOverflow = false;
      port.sysex.push_back(b);
    } else if (b == 0xF7) {
      if (!port.sysex.empty() && !port.sysexOverflow) {
        port.sysex.push_back(b);
        port.dispatcher->sysex(port.source, port.sysex.data(), port.sysex.size(), *port.gate);
      }
      port.sysex.clear();
    } else if (b >= 0xF8) {
      // real time inside SysEx: pass through
      Ump p = umpSystem(b, 0, 0, 0);
      p.source = port.source;
      p.timeMicros = nowMicros();
      port.dispatcher->ump(p, *port.gate);
    } else if (!port.sysex.empty()) {
      if (port.sysex.size() < kMaxSysEx) port.sysex.push_back(b);
      else port.sysexOverflow = true;
    }
  }
}

void CALLBACK midiInProc(HMIDIIN, UINT msg, DWORD_PTR instance, DWORD_PTR param1, DWORD_PTR) {
  auto* port = reinterpret_cast<Port*>(instance);
  if (!port) return;
  switch (msg) {
    case MIM_DATA: {
      const auto v = static_cast<uint32_t>(param1);
      const uint8_t bytes[3] = {uint8_t(v & 0xFF), uint8_t((v >> 8) & 0xFF), uint8_t((v >> 16) & 0xFF)};
      const int extra = dataBytes(bytes[0]);
      const size_t n = extra < 0 ? 1 : size_t(1 + extra);
      const uint64_t t = nowMicros();
      for (size_t i = 0; i < n; ++i)
        port->shortConv.feed(bytes[i], 0, port->source, [&](Ump p) {
          p.timeMicros = t;
          port->dispatcher->ump(p, *port->gate);
        });
      break;
    }
    case MIM_LONGDATA: {
      auto* hdr = reinterpret_cast<MIDIHDR*>(param1);
      if (!hdr) break;
      if (hdr->dwBytesRecorded > 0 && port->gate->active.load(std::memory_order_relaxed))
        feedSysEx(*port, reinterpret_cast<const uint8_t*>(hdr->lpData), hdr->dwBytesRecorded);
      port->recycler->push(port, hdr);
      break;
    }
    case MIM_LONGERROR: {
      auto* hdr = reinterpret_cast<MIDIHDR*>(param1);
      port->sysex.clear();
      if (hdr) port->recycler->push(port, hdr);
      break;
    }
    default:
      break;
  }
}

std::wstring inErr(MMRESULT r) {
  wchar_t buf[MAXERRORLENGTH] = {};
  midiInGetErrorTextW(r, buf, MAXERRORLENGTH);
  return std::wstring(buf) + L" (" + std::to_wstring(r) + L")";
}

std::wstring outErr(MMRESULT r) {
  wchar_t buf[MAXERRORLENGTH] = {};
  midiOutGetErrorTextW(r, buf, MAXERRORLENGTH);
  return std::wstring(buf) + L" (" + std::to_wstring(r) + L")";
}

// "MIDIIN2 (Foo)" and "MIDIOUT2 (Foo)" are the same USB device; so are "Foo" and "Foo".
std::wstring deviceKey(std::wstring n) {
  for (auto& c : n) c = wchar_t(std::towlower(c));
  for (const wchar_t* prefix : {L"midiin", L"midiout"}) {
    const size_t len = std::wcslen(prefix);
    if (n.compare(0, len, prefix) == 0) {
      size_t i = len;
      while (i < n.size() && std::iswdigit(n[i])) ++i;
      while (i < n.size() && n[i] == L' ') ++i;
      if (i < n.size() && n[i] == L'(' && n.back() == L')') return n.substr(i + 1, n.size() - i - 2);
    }
  }
  for (const wchar_t* suffix : {L" in", L" input", L" out", L" output"}) {
    const size_t len = std::wcslen(suffix);
    if (n.size() > len && n.compare(n.size() - len, len, suffix) == 0) return n.substr(0, n.size() - len);
  }
  return n;
}

int findOutputFor(const std::wstring& inputName) {
  const std::wstring key = deviceKey(inputName);
  const UINT n = midiOutGetNumDevs();
  for (UINT i = 0; i < n; ++i) {
    MIDIOUTCAPSW caps{};
    if (midiOutGetDevCapsW(i, &caps, sizeof caps) != MMSYSERR_NOERROR) continue;
    if (caps.wTechnology == MOD_SWSYNTH || caps.wTechnology == MOD_WAVETABLE) continue;  // GS Wavetable etc.
    if (deviceKey(caps.szPname) == key) return int(i);
  }
  return -1;
}

}  // namespace

class WinmmBackend final : public Backend {
 public:
  WinmmBackend(std::shared_ptr<Dispatcher> d, std::shared_ptr<SourceRegistry> s)
      : dispatcher_(std::move(d)), sources_(std::move(s)) {}
  ~WinmmBackend() override { closeAll(); }

  std::wstring name() const override { return L"WinMM (MIDI 1.0)"; }
  bool usesUmp() const override { return false; }

  std::vector<MidiEndpoint> endpoints() override {
    std::vector<MidiEndpoint> out;
    const UINT n = midiInGetNumDevs();
    for (UINT i = 0; i < n; ++i) {
      MIDIINCAPSW caps{};
      if (midiInGetDevCapsW(i, &caps, sizeof caps) != MMSYSERR_NOERROR) continue;
      MidiEndpoint e;
      e.id = L"winmm:" + std::to_wstring(i);
      e.name = caps.szPname;
      e.transport = L"WinMM";
      e.canSend = findOutputFor(e.name) >= 0;
      const auto key = deviceKey(e.name);
      e.loopback = key == L"default loopback a" || key == L"default loopback b";
      e.source = sources_->indexFor(e.id, e.name);
      out.push_back(std::move(e));
    }
    return out;
  }

  std::vector<MidiEndpoint> opened() override {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<MidiEndpoint> out;
    for (const auto& p : ports_) {
      MidiEndpoint e;
      e.id = L"winmm:" + std::to_wstring(p->deviceIndex);
      e.name = p->name;
      e.transport = L"WinMM";
      e.source = p->source;
      out.push_back(std::move(e));
    }
    return out;
  }

  bool open(const std::wstring& id, std::wstring* error) override {
    closeAll();
    std::lock_guard<std::mutex> lock(mutex_);
    std::wstring err;
    int opened = 0, failed = 0, matched = 0;
    for (const auto& e : endpoints()) {
      if (!id.empty() && e.id != id) continue;
      ++matched;
      if (openOne(e, &err)) ++opened;
      else ++failed;
    }
    if (!id.empty() && matched == 0) err = L"No such WinMM input: " + id;
    if (error) *error = err;
    return id.empty() ? (failed == 0 || opened > 0) : opened > 0;
  }

  void closeAll() override {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& p : ports_) closePort(*p);
    ports_.clear();
  }

  bool sendSysEx(uint16_t source, uint8_t, const uint8_t* payload, size_t size, std::wstring* error) override {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& p : ports_) {
      if (p->source != source) continue;
      if (!p->outTried) {
        p->outTried = true;
        const int idx = findOutputFor(p->name);
        if (idx >= 0) {
          const MMRESULT r = midiOutOpen(&p->out, UINT(idx), 0, 0, CALLBACK_NULL);
          if (r != MMSYSERR_NOERROR) {
            p->out = nullptr;
            if (error) *error = L"midiOutOpen: " + outErr(r);
            return false;
          }
        }
      }
      if (!p->out) {
        if (error) *error = L"no output port found for " + p->name;
        return false;
      }
      std::vector<char> msg(size + 2);
      msg[0] = char(0xF0);
      std::copy(payload, payload + size, msg.begin() + 1);
      msg.back() = char(0xF7);
      MIDIHDR h{};
      h.lpData = msg.data();
      h.dwBufferLength = DWORD(msg.size());
      h.dwBytesRecorded = DWORD(msg.size());
      MMRESULT r = midiOutPrepareHeader(p->out, &h, sizeof h);
      if (r == MMSYSERR_NOERROR) r = midiOutLongMsg(p->out, &h, sizeof h);
      if (r != MMSYSERR_NOERROR) {
        if (h.dwFlags & MHDR_PREPARED) midiOutUnprepareHeader(p->out, &h, sizeof h);
        if (error) *error = L"midiOutLongMsg: " + outErr(r);
        return false;
      }
      // Wait for the driver to finish with the buffer (CI replies are small).
      for (int i = 0; i < 500 && !(h.dwFlags & MHDR_DONE); ++i) Sleep(1);
      while (midiOutUnprepareHeader(p->out, &h, sizeof h) == MIDIERR_STILLPLAYING) Sleep(1);
      return true;
    }
    if (error) *error = L"endpoint is not open";
    return false;
  }

 private:
  bool openOne(const MidiEndpoint& e, std::wstring* err) {
    auto port = std::make_unique<Port>();
    port->deviceIndex = UINT(std::stoul(e.id.substr(6)));
    port->source = e.source;
    port->name = e.name;
    port->dispatcher = dispatcher_;
    port->recycler = &recycler_;
    MMRESULT r = midiInOpen(&port->handle, port->deviceIndex, reinterpret_cast<DWORD_PTR>(&midiInProc),
                            reinterpret_cast<DWORD_PTR>(port.get()), CALLBACK_FUNCTION);
    if (r != MMSYSERR_NOERROR) {
      *err = L"midiInOpen(" + e.name + L"): " + inErr(r);
      return false;
    }
    port->memory = std::make_unique<char[]>(kSysExBuffers * kSysExBufferSize);
    for (int i = 0; i < kSysExBuffers; ++i) {
      MIDIHDR& h = port->headers[i];
      h.lpData = port->memory.get() + i * kSysExBufferSize;
      h.dwBufferLength = kSysExBufferSize;
      if (midiInPrepareHeader(port->handle, &h, sizeof h) == MMSYSERR_NOERROR) midiInAddBuffer(port->handle, &h, sizeof h);
    }
    r = midiInStart(port->handle);
    if (r != MMSYSERR_NOERROR) {
      *err = L"midiInStart(" + e.name + L"): " + inErr(r);
      closePort(*port);
      return false;
    }
    ports_.push_back(std::move(port));
    return true;
  }

  void closePort(Port& p) {
    if (p.out) {
      midiOutReset(p.out);
      midiOutClose(p.out);
      p.out = nullptr;
    }
    if (!p.handle) return;
    dispatcher_->deactivate(*p.gate, p.source);
    recycler_.markClosing(&p);
    midiInStop(p.handle);
    midiInReset(p.handle);  // returns pending SysEx buffers
    for (auto& h : p.headers)
      if (h.dwFlags & MHDR_PREPARED) midiInUnprepareHeader(p.handle, &h, sizeof h);
    midiInClose(p.handle);
    recycler_.purge(&p);
    p.handle = nullptr;
  }

  std::shared_ptr<Dispatcher> dispatcher_;
  std::shared_ptr<SourceRegistry> sources_;
  std::mutex mutex_;
  std::vector<std::unique_ptr<Port>> ports_;
  Recycler recycler_;
};

std::unique_ptr<Backend> createWinmmBackend(std::shared_ptr<Dispatcher> d, std::shared_ptr<SourceRegistry> s,
                                            std::wstring* status) {
  auto b = std::make_unique<WinmmBackend>(std::move(d), std::move(s));
  if (status)
    *status = L"WinMM MIDI 1.0 (" + std::to_wstring(midiInGetNumDevs()) + L" inputs, " +
              std::to_wstring(midiOutGetNumDevs()) + L" outputs)";
  return b;
}

}  // namespace alembic::win::midi_detail
