// Windows MIDI Services backend (native UMP / MIDI 2.0) through the
// Microsoft.Windows.Devices.Midi2 app SDK. The C++/WinRT projection is
// generated at configure time (see CMakeLists.txt); without it this file
// compiles to a stub and the app uses WinMM.
//
// Ported from MIDI2Sound's midi_input_midi2.cpp; sending is SysEx7 UMP built
// by ci::packetizeSysEx7 on the same bidirectional connection.

#include "win/midi_backend.h"

#if ALEMBIC_HAVE_WMS

#include "win/win_common.h"

#include "ci/sysex7.h"
#include "win/midi2_initializer.hpp"
#include "win/mta_thread.h"

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Microsoft.Windows.Devices.Midi2.h>

#include <cwchar>

namespace alembic::win::midi_detail {

namespace midi2 = winrt::Microsoft::Windows::Devices::Midi2;

namespace {

std::wstring hrText(HRESULT hr) {
  wchar_t buf[32];
  swprintf(buf, 32, L"0x%08X", static_cast<unsigned>(hr));
  return buf;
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
        sdkVersion_ = init_->InstalledSdkVersion();
        hr = init_->EnsureServiceAvailable();
        if (FAILED(hr)) {
          *status = L"Windows MIDI Services SDK " + sdkVersion_ + L" could not reach the MIDI service (" +
                    hrText(hr) + L")";
          init_->ShutdownSdkRuntime();
          init_.reset();
          return false;
        }
        const uint64_t freq = midi2::MidiClock::TimestampFrequency();
        timestampsAreQpc_ = static_cast<int64_t>(freq) == qpcFrequency();

        session_ = midi2::MidiSession::Create(L"Alembic");
        if (!session_) {
          *status = L"MidiSession::Create failed";
          init_->ShutdownSdkRuntime();
          init_.reset();
          return false;
        }
        *status = L"Windows MIDI Services SDK " + sdkVersion_ + L" (UMP)" +
                  (timestampsAreQpc_ ? L"" : L" [MidiClock is not QPC-based; using receive time]");
        return true;
      } catch (const winrt::hresult_error& e) {
        *status = L"Windows MIDI Services error " + hrText(e.code()) + L": " + std::wstring(e.message());
      } catch (...) {
        *status = L"Windows MIDI Services: unknown error during initialization";
      }
      session_ = nullptr;
      if (init_) init_->ShutdownSdkRuntime();
      init_.reset();
      return false;
    });
  }

  std::wstring name() const override { return L"Windows MIDI Services (UMP)"; }
  bool usesUmp() const override { return true; }

  std::vector<MidiEndpoint> endpoints() override {
    return mta_.run([&] {
      std::vector<MidiEndpoint> out;
      try {
        enumerate(out, nullptr);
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
      std::wstring err;
      int opened = 0, failed = 0;
      try {
        std::vector<MidiEndpoint> list;
        std::vector<midi2::MidiEndpointDeviceInformation> devs;
        enumerate(list, &devs);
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
      if (error) *error = err;
      if (!id.empty()) return opened > 0;
      return failed == 0 || opened > 0;
    });
  }

  void closeAll() override {
    mta_.run([&] { closeOnMta(); });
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
    winrt::event_token token{};
    std::shared_ptr<ConnectionGate> gate;
    std::wstring id;
    uint16_t source = 0;
  };

  void enumerate(std::vector<MidiEndpoint>& out, std::vector<midi2::MidiEndpointDeviceInformation>* devsOut) {
    using F = midi2::MidiEndpointDeviceInformationFilters;
    const auto filters = static_cast<F>(static_cast<uint32_t>(F::AllStandardEndpoints) |
                                        static_cast<uint32_t>(F::DiagnosticLoopback));
    auto all = midi2::MidiEndpointDeviceInformation::FindAll(
        midi2::MidiEndpointDeviceInformationSortOrder::Name, filters);
    for (const auto& d : all) {
      const auto purpose = d.EndpointPurpose();
      if (purpose == midi2::MidiEndpointDevicePurpose::DiagnosticPing ||
          purpose == midi2::MidiEndpointDevicePurpose::VirtualDeviceResponder ||
          purpose == midi2::MidiEndpointDevicePurpose::InBoxGeneralMidiSynth)
        continue;
      MidiEndpoint info;
      info.id = std::wstring(d.EndpointDeviceId());
      info.name = std::wstring(d.Name());
      const auto t = d.GetTransportSuppliedInfo();
      info.transport = transportLabel(std::wstring(t.TransportCode));
      info.nativeUmp = t.NativeDataFormat == midi2::MidiEndpointNativeDataFormat::UniversalMidiPacketFormat;
      info.canSend = true;  // every Windows MIDI Services connection is bidirectional
      info.source = sources_->indexFor(info.id, info.name);
      out.push_back(std::move(info));
      if (devsOut) devsOut->push_back(d);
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
      if (!conn.Open()) {
        conn.MessageReceived(token);
        session_.DisconnectEndpointConnection(conn.ConnectionId());
        *err = L"Open() failed for " + info.name;
        return false;
      }
      conns_.push_back(Conn{conn, token, gate, info.id, info.source});
      return true;
    } catch (const winrt::hresult_error& e) {
      *err = L"Opening " + info.name + L" failed: " + hrText(e.code()) + L" " + std::wstring(e.message());
      return false;
    }
  }

  void closeOnMta() {
    for (auto& c : conns_) {
      dispatcher_->deactivate(*c.gate);  // no more PacketFn calls from this connection
      try {
        c.connection.MessageReceived(c.token);
        if (session_) session_.DisconnectEndpointConnection(c.connection.ConnectionId());
      } catch (...) {
      }
      c.connection = nullptr;
    }
    conns_.clear();
  }

  void shutdownOnMta() {
    closeOnMta();
    try {
      if (session_) session_.Close();
    } catch (...) {
    }
    session_ = nullptr;
    if (init_) {
      init_->ShutdownSdkRuntime();
      init_.reset();
    }
    winrt::uninit_apartment();
  }

  std::shared_ptr<Dispatcher> dispatcher_;
  std::shared_ptr<SourceRegistry> sources_;
  // Touched only on the MTA thread:
  std::unique_ptr<sdkinit::MidiDesktopAppSdkInitializer> init_;
  midi2::MidiSession session_{nullptr};
  std::vector<Conn> conns_;
  std::wstring sdkVersion_;
  bool timestampsAreQpc_ = true;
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
