// Windows MIDI Services backend (native UMP / MIDI 2.0) through the
// Windows.Devices.Midi2 API or the legacy App SDK. The C++/WinRT projection is
// generated at configure time (see CMakeLists.txt); without it this file
// compiles to a stub and the app uses WinMM.
//
// Ported from MIDI2Sound's midi_input_midi2.cpp; sending is SysEx7 UMP built
// by ci::packetizeSysEx7 on the same bidirectional connection.

#include "win/midi_backend.h"

#if ALEMBIC_HAVE_WMS

#include "win/win_common.h"

#include "ci/sysex7.h"
#include "win/mta_thread.h"

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#if ALEMBIC_WMS_INBOX_API
#include <winrt/Windows.Devices.Midi2.h>
#include <winrt/Windows.Devices.Midi2.Enumeration.h>
#else
#include "win/midi2_initializer.hpp"
#include <winrt/Microsoft.Windows.Devices.Midi2.h>
#endif

#include <algorithm>
#include <cwchar>
#include <optional>

namespace alembic::win::midi_detail {

#if ALEMBIC_WMS_INBOX_API
namespace midi2 = winrt::Windows::Devices::Midi2;
namespace midiEnum = midi2::Enumeration;
#else
namespace midi2 = winrt::Microsoft::Windows::Devices::Midi2;
namespace midiEnum = midi2;
#endif

namespace {

#if ALEMBIC_WMS_INBOX_API
bool supportsMidiApi() {
  using RtlGetVersion = LONG(WINAPI*)(OSVERSIONINFOW*);
  const auto getVersion = reinterpret_cast<RtlGetVersion>(
      GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
  OSVERSIONINFOW version{};
  version.dwOSVersionInfoSize = sizeof(version);
  return getVersion && getVersion(&version) == 0 && version.dwBuildNumber >= 26200;  // 11 25H2
}
#endif

std::wstring hrText(HRESULT hr) {
  wchar_t buf[32];
  swprintf(buf, 32, L"0x%08X", static_cast<unsigned>(hr));
  return buf;
}

// The process id of Windows' MIDI service: 0 while it isn't running, no value
// if it can't be read. A new id means every session made before it is dead,
// although Windows keeps listing the endpoints and reports no error.
std::optional<DWORD> midiServicePid() {
  std::optional<DWORD> pid;
  if (SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT)) {
    if (SC_HANDLE service = OpenServiceW(manager, L"midisrv", SERVICE_QUERY_STATUS)) {
      SERVICE_STATUS_PROCESS s{};
      DWORD needed = 0;
      if (QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, reinterpret_cast<BYTE*>(&s), sizeof s, &needed))
        pid = s.dwCurrentState == SERVICE_RUNNING ? s.dwProcessId : 0;
      CloseServiceHandle(service);
    }
    CloseServiceHandle(manager);
  }
  return pid;
}

std::wstring transportLabel(const std::wstring& code) {
  struct M { const wchar_t* code; const wchar_t* label; };
  static const M kMap[] = {
      {L"KS", L"USB/KS (UMP driver)"}, {L"KSA", L"USB/KS (MIDI 1.0 driver)"},
      {L"LOOP", L"Loopback"},          {L"BLOOP", L"Basic loopback"},
      {L"DIAG", L"Diagnostics loopback"}, {L"APP", L"Virtual (app)"},
      {L"VIRT", L"Virtual (app)"},     {L"NET2UDP", L"Network MIDI 2.0"},
      {L"NET", L"Network"},            {L"RTP", L"RTP-MIDI"},
      {L"BLE10", L"Bluetooth LE"},     {L"BLE", L"Bluetooth LE"},
      {L"SYNTH", L"Synth"},
  };
  if (code.empty()) return L"Windows MIDI Services";
  for (const auto& m : kMap)
    if (_wcsicmp(m.code, code.c_str()) == 0) return std::wstring(m.label) + L" [" + code + L"]";
  return code;
}

}  // namespace

class WmsBackend final : public Backend {
 public:
  WmsBackend(std::shared_ptr<Dispatcher> d, std::shared_ptr<SourceRegistry> s)
      : dispatcher_(std::move(d)), sources_(std::move(s)),
        mta_([] { winrt::init_apartment(winrt::apartment_type::multi_threaded); },
             [this] { shutdownOnMta(); }) {}

  ~WmsBackend() override {
    // Everything WinRT is released on the MTA thread itself (onStop), then the apartment ends.
    mta_.stop();
  }

  bool start(std::wstring* status) {
    return mta_.run([&]() -> bool {
      try {
        std::wstring api;
#if ALEMBIC_WMS_INBOX_API
        if (!supportsMidiApi()) {
          *status = L"Windows.Devices.Midi2 requires Windows 11 25H2 or later";
          return false;
        }
        if (!midi2::MidiApi::EnsureServiceAvailable()) {
          *status = L"Windows MIDI Services API could not reach the MIDI service";
          return false;
        }
        api = midi2::MidiApi::IsSystemProvided() ? L"system API" : L"app-local API";
#else
        HRESULT hr = sdkinit::MidiDesktopAppSdkInitializer::IsServiceInstalled();
        if (FAILED(hr)) {
          *status = L"Windows MIDI Services not installed (MidiSrvTransport " + hrText(hr) + L")";
          return false;
        }
        init_ = std::make_unique<sdkinit::MidiDesktopAppSdkInitializer>();
        hr = init_->InitializeSdkRuntime();
        if (FAILED(hr)) {
          *status = L"Windows MIDI Services SDK runtime not installed/registered (MidiClientInitializer " +
                    hrText(hr) + L"; get it from https://aka.ms/MidiServicesLatestSdkRuntimeInstaller)";
          init_.reset();
          return false;
        }
        api = L"SDK " + init_->InstalledSdkVersion();
        hr = init_->EnsureServiceAvailable();
        if (FAILED(hr)) {
          *status = L"Windows MIDI Services " + api + L" could not reach the MIDI service (" +
                    hrText(hr) + L")";
          shutdownSdk();
          return false;
        }
#endif
        const uint64_t freq = midi2::MidiClock::TimestampFrequency();
        timestampsAreQpc_ = static_cast<int64_t>(freq) == qpcFrequency();

        if (!createSession()) {
          *status = L"MidiSession::Create failed";
          shutdownSdk();
          return false;
        }
        *status = L"Windows MIDI Services " + api + L" (UMP)" +
                  (timestampsAreQpc_ ? L"" : L" [MidiClock is not QPC-based; using receive time]");
        return true;
      } catch (const winrt::hresult_error& e) {
        *status = L"Windows MIDI Services error " + hrText(e.code()) + L": " + std::wstring(e.message());
      } catch (...) {
        *status = L"Windows MIDI Services: unknown error during initialization";
      }
      session_ = nullptr;
      shutdownSdk();
      return false;
    });
  }

  bool maintain(MidiLinkChange* change) override {
    const uint64_t now = GetTickCount64();
    if (now - checkedMs_ >= kCheckMs && !checking_.exchange(true)) {
      checkedMs_ = now;
      mta_.post([this] {
        try {
          check();
        } catch (...) {
          // Tried again at the next check.
        }
        checking_ = false;
      });
    }
    if (checking_) return false;  // report a check's closing and opening together
    std::lock_guard<std::mutex> lock(changeMutex_);
    if (!changed_) return false;
    changed_ = false;
    if (change) *change = std::move(change_);
    change_ = {};
    return true;
  }

  bool serviceRunning() const override { return serviceRunning_; }

  std::wstring name() const override { return L"Windows MIDI Services (UMP)"; }
  bool usesUmp() const override { return true; }

  std::vector<MidiEndpoint> endpoints() override {
    return mta_.run([&] {
      std::vector<MidiEndpoint> out;
      try {
        enumerate(out);
      } catch (...) {
      }
      return out;
    });
  }

  std::vector<MidiEndpoint> opened() override {
    return mta_.run([&] {
      std::vector<MidiEndpoint> out;
      for (const auto& c : conns_) {
        MidiEndpoint e;
        e.id = c.id;
        e.source = c.source;
        if (!sources_->name(c.source, &e.name)) e.name = c.id;
        out.push_back(std::move(e));
      }
      return out;
    });
  }

  bool open(const std::wstring& id, std::wstring* error) override {
    return mta_.run([&]() -> bool {
      closeOnMta();
      link_.want(id);
      std::wstring err;
      int opened = 0, failed = 0;
      try {
        renewSession();
        if (!session_) {
          if (error) *error = L"Windows' MIDI service isn't running";
          return false;
        }
        std::vector<MidiEndpoint> list;
        enumerate(list);
        for (size_t i = 0; i < list.size(); ++i) {
          if (!id.empty() && _wcsicmp(list[i].id.c_str(), id.c_str()) != 0) continue;
          if (openOne(list[i], &err)) ++opened;
          else ++failed;
        }
        if (!id.empty() && opened == 0 && failed == 0) {
          // Not in the enumerated list (e.g. a filtered endpoint): try the id directly.
          MidiEndpoint info;
          info.id = id;
          info.name = id;
          info.canSend = true;
          info.source = sources_->indexFor(id, id);
          if (openOne(info, &err)) ++opened;
          else ++failed;
        }
      } catch (const winrt::hresult_error& e) {
        err = L"Windows MIDI Services error " + hrText(e.code()) + L": " + std::wstring(e.message());
        ++failed;
      }
      {
        // The caller knows about these; maintain() reports what happens by itself.
        std::lock_guard<std::mutex> lock(changeMutex_);
        change_ = {};
        changed_ = false;
      }
      if (error) *error = err;
      if (!id.empty()) return opened > 0;
      return failed == 0 || opened > 0;
    });
  }

  void closeAll() override {
    mta_.run([&] {
      link_.wantNothing();
      closeOnMta();
    });
  }

  bool sendSysEx(uint16_t source, uint8_t group, const uint8_t* payload, size_t size, std::wstring* err) override {
    const auto packets = ci::packetizeSysEx7(group, payload, size, source);
    std::vector<uint32_t> words;
    words.reserve(packets.size() * 2);
    for (const auto& p : packets) {
      words.push_back(p.w[0]);
      words.push_back(p.w[1]);
    }
    return mta_.run([&]() -> bool {
      for (auto& c : conns_) {
        if (c.source != source) continue;
        try {
          for (size_t i = 0; i + 1 < words.size(); i += 2) {
            const auto r = c.connection.SendSingleMessageWordArray(
                0, static_cast<uint32_t>(i), 2, winrt::array_view<uint32_t const>(words.data(), words.data() + words.size()));
            if (midi2::MidiEndpointConnection::SendMessageFailed(r)) {
              if (err) *err = L"SendSingleMessageWordArray failed";
              return false;
            }
          }
          return true;
        } catch (const winrt::hresult_error& e) {
          if (err) *err = L"send failed: " + hrText(e.code()) + L" " + std::wstring(e.message());
          return false;
        }
      }
      if (err) *err = L"endpoint is not open";
      return false;
    });
  }

 private:
  struct Conn {
    midi2::MidiEndpointConnection connection{nullptr};
    winrt::event_token token{}, lostToken{};
    std::shared_ptr<ConnectionGate> gate;
    std::wstring id;
    uint16_t source = 0;
  };

  static constexpr uint64_t kCheckMs = 1000;

  bool createSession() {
    // Read first: if the service restarts right after, the next check notices.
    servicePid_ = midiServicePid();
    serviceRunning_ = !servicePid_ || *servicePid_ != 0;
    session_ = midi2::MidiSession::Create(L"Alembic");
    return bool(session_);
  }

  // Replaces a session whose service is gone. Without a running service there is none after.
  // True if there is a new one.
  bool renewSession() {
    const auto pid = midiServicePid();
    if (pid) serviceRunning_ = *pid != 0;
    if (session_ && (!pid || !servicePid_ || *pid == *servicePid_)) return false;
    if (session_) {
      while (!conns_.empty()) closeConn(conns_.size() - 1);
      try {
        session_.Close();
      } catch (...) {
      }
      session_ = nullptr;
    }
    return pid && *pid != 0 && createSession();
  }

  // Puts back what was chosen with open(). Every second, on the MTA thread.
  void check() {
    if (!link_.active()) return;
    const bool renewed = renewSession();
    if (renewed) {
      std::lock_guard<std::mutex> lock(changeMutex_);
      change_.serviceRestarted = changed_ = true;
    }
    if (!session_) return;
    std::vector<MidiEndpoint> list;
    enumerate(list);
    std::vector<std::wstring> present;
    for (const auto& e : list) present.push_back(e.id);
    std::vector<MidiReconnect::Open> open;
    for (const auto& c : conns_) open.push_back({c.id, c.gate->lost.load()});
    const auto plan = link_.plan(present, open, GetTickCount64());
    for (const auto& id : plan.close)
      for (size_t i = conns_.size(); i-- > 0;)
        if (conns_[i].id == id) closeConn(i);
    for (const auto& e : list) {
      if (std::find(plan.open.begin(), plan.open.end(), e.id) == plan.open.end()) continue;
      std::wstring err;
      const bool ok = openOne(e, &err);
      link_.tried(e.id, ok, GetTickCount64());
      if (ok) {
        std::lock_guard<std::mutex> lock(changeMutex_);
        changed_ = true;
      }
    }
  }

  void enumerate(std::vector<MidiEndpoint>& out) {
    using F = midiEnum::MidiEndpointDeviceInformationFilters;
    const auto filters = static_cast<F>(static_cast<uint32_t>(F::AllStandardEndpoints) |
                                        static_cast<uint32_t>(F::DiagnosticLoopback));
    auto all = midiEnum::MidiEndpointDeviceInformation::FindAll(
        midiEnum::MidiEndpointDeviceInformationSortOrder::Name, filters);
    for (const auto& d : all) {
      const auto purpose = d.EndpointPurpose();
      if (purpose == midiEnum::MidiEndpointDevicePurpose::DiagnosticPing ||
          purpose == midiEnum::MidiEndpointDevicePurpose::VirtualDeviceResponder ||
          purpose == midiEnum::MidiEndpointDevicePurpose::InBoxGeneralMidiSynth)
        continue;
      MidiEndpoint info;
      info.id = std::wstring(d.EndpointDeviceId());
      info.name = std::wstring(d.Name());
      const auto t = d.GetTransportSuppliedInfo();
#if ALEMBIC_WMS_INBOX_API
      const std::wstring code(t.TransportCode());
      const auto format = t.NativeDataFormat();
#else
      const std::wstring code(t.TransportCode);
      const auto format = t.NativeDataFormat;
#endif
      info.transport = transportLabel(code);
      info.loopback = _wcsicmp(code.c_str(), L"LOOP") == 0 ||
                      _wcsicmp(code.c_str(), L"BLOOP") == 0 ||
                      _wcsicmp(code.c_str(), L"DIAG") == 0;
      info.nativeUmp = format == midiEnum::MidiEndpointNativeDataFormat::UniversalMidiPacketFormat;
      info.canSend = true;  // every Windows MIDI Services connection is bidirectional
      info.source = sources_->indexFor(info.id, info.name);
      out.push_back(std::move(info));
    }
  }

  bool openOne(const MidiEndpoint& info, std::wstring* err) {
    try {
      auto conn = session_.CreateEndpointConnection(info.id);
      if (!conn) {
        *err = L"CreateEndpointConnection failed for " + info.name;
        return false;
      }
      auto gate = std::make_shared<ConnectionGate>();
      auto disp = dispatcher_;
      const uint16_t src = info.source;
      const bool qpc = timestampsAreQpc_;
      auto token = conn.MessageReceived(
          [disp, gate, src, qpc](midi2::IMidiMessageReceivedEventSource const&,
                                 midi2::MidiMessageReceivedEventArgs const& args) {
            try {
              Ump p;
              uint32_t w0 = 0, w1 = 0, w2 = 0, w3 = 0;
              args.FillWords(w0, w1, w2, w3);
              p.w[0] = w0;
              p.w[1] = w1;
              p.w[2] = w2;
              p.w[3] = w3;
              p.words = umpWordCount(static_cast<uint8_t>(w0 >> 28));
              for (uint8_t i = p.words; i < 4; ++i) p.w[i] = 0;
              p.timeMicros = qpc ? qpcToMicros(static_cast<int64_t>(args.Timestamp())) : nowMicros();
              p.source = src;
              disp->ump(p, *gate);
            } catch (...) {
              // never let an exception cross the WinRT ABI boundary
            }
          });
      const auto lostToken = conn.EndpointDeviceDisconnected([gate](auto const&, auto const&) { gate->lost = true; });
      if (!conn.Open()) {
        conn.MessageReceived(token);
        conn.EndpointDeviceDisconnected(lostToken);
        session_.DisconnectEndpointConnection(conn.ConnectionId());
        *err = L"Open() failed for " + info.name;
        return false;
      }
      conns_.push_back(Conn{conn, token, lostToken, gate, info.id, info.source});
      return true;
    } catch (const winrt::hresult_error& e) {
      *err = L"Opening " + info.name + L" failed: " + hrText(e.code()) + L" " + std::wstring(e.message());
      return false;
    }
  }

  void closeOnMta() {
    while (!conns_.empty()) closeConn(conns_.size() - 1);
  }

  void closeConn(size_t index) {
    Conn c = std::move(conns_[index]);
    conns_.erase(conns_.begin() + std::ptrdiff_t(index));
    dispatcher_->deactivate(*c.gate, c.source);  // no more sink calls from this connection
    try {
      c.connection.MessageReceived(c.token);
      c.connection.EndpointDeviceDisconnected(c.lostToken);
      if (session_) session_.DisconnectEndpointConnection(c.connection.ConnectionId());
    } catch (...) {
    }
    std::lock_guard<std::mutex> lock(changeMutex_);
    change_.closed.push_back(c.source);
    changed_ = true;
  }

  void shutdownOnMta() {
    closeOnMta();
    try {
      if (session_) session_.Close();
    } catch (...) {
    }
    session_ = nullptr;
    shutdownSdk();
    winrt::uninit_apartment();
  }

  void shutdownSdk() {
#if !ALEMBIC_WMS_INBOX_API
    if (init_) {
      init_->ShutdownSdkRuntime();
      init_.reset();
    }
#endif
  }

  std::shared_ptr<Dispatcher> dispatcher_;
  std::shared_ptr<SourceRegistry> sources_;
  // Touched only on the MTA thread:
#if !ALEMBIC_WMS_INBOX_API
  std::unique_ptr<sdkinit::MidiDesktopAppSdkInitializer> init_;
#endif
  midi2::MidiSession session_{nullptr};
  std::vector<Conn> conns_;
  bool timestampsAreQpc_ = true;
  MidiReconnect link_;
  std::optional<DWORD> servicePid_;  // the service session_ belongs to
  // Shared with the control thread:
  std::atomic<bool> serviceRunning_{true}, checking_{false};
  std::mutex changeMutex_;
  MidiLinkChange change_;  // guarded by changeMutex_, with changed_
  bool changed_ = false;
  uint64_t checkedMs_ = 0;  // control thread only
  // Declared last: constructed after (and stopped before) the members its thread uses.
  MtaThread mta_;
};

std::unique_ptr<Backend> createWmsBackend(std::shared_ptr<Dispatcher> dispatcher,
                                                std::shared_ptr<SourceRegistry> sources, std::wstring* status) {
  auto b = std::make_unique<WmsBackend>(std::move(dispatcher), std::move(sources));
  std::wstring s;
  if (!b->start(&s)) {
    if (status) *status = s;
    return nullptr;
  }
  if (status) *status = s;
  return b;
}

}  // namespace alembic::win::midi_detail

#else  // !ALEMBIC_HAVE_WMS

namespace alembic::win::midi_detail {
std::unique_ptr<Backend> createWmsBackend(std::shared_ptr<Dispatcher>, std::shared_ptr<SourceRegistry>,
                                                std::wstring* status) {
  if (status) *status = L"Windows MIDI Services support not compiled in (SDK .winmd not found at build time)";
  return nullptr;
}
}  // namespace alembic::win::midi_detail

#endif
