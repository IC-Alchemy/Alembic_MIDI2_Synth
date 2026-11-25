// WASAPI shared-mode, event-driven output (ported from MIDI2Sound).
//
// COM threading: every device-object create/release runs on a short-lived helper
// thread that joins the MTA, and the Impl holds CoIncrementMTAUsage() for its
// lifetime so the MTA (and the objects living in it) survive between calls. The
// render thread also joins the MTA, so it can use the same interface pointers
// directly. This means open()/close()/listDevices() work no matter which apartment
// (STA, MTA or none) the caller's thread is in -- RPC_E_CHANGED_MODE never arises
// on the caller's thread because we never call CoInitializeEx there.
//
// Render loop: wait(stop | audio event) -> GetCurrentPadding -> GetBuffer ->
// RenderFn -> (convert) -> ReleaseBuffer. No allocation, locks or logging inside.

#include "win/audio_out.h"

#include "win/win_common.h"

#include <avrt.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <propidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <future>
#include <mutex>
#include <thread>

using Microsoft::WRL::ComPtr;

namespace alembic::win {
namespace {

// Defined locally so we need neither initguid.h tricks nor ksuser.lib.
// PKEY_Device_FriendlyName {a45c254e-df1c-4efd-8020-67d146a850e0}, 14
const PROPERTYKEY kPkeyFriendlyName = {
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
// KSDATAFORMAT_SUBTYPE_PCM / IEEE_FLOAT
const GUID kSubtypePcm = {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
const GUID kSubtypeFloat = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};

enum class SampleKind { Unsupported, Float32, Int16, Int24Packed, Int32 };

std::wstring hrText(const wchar_t* what, HRESULT hr) {
  wchar_t buf[160];
  swprintf(buf, 160, L"%s failed (hr=0x%08X)", what, static_cast<unsigned>(hr));
  return buf;
}

bool isDeviceLost(HRESULT hr) {
  return hr == AUDCLNT_E_DEVICE_INVALIDATED || hr == AUDCLNT_E_RESOURCES_INVALIDATED ||
         hr == AUDCLNT_E_SERVICE_NOT_RUNNING;
}

// Run f on a fresh thread that has joined the MTA, and wait for it.
template <class F>
void runInMta(F&& f) {
  std::thread t([&f] {
    const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    f();
    if (SUCCEEDED(hr)) CoUninitialize();
  });
  t.join();
}

SampleKind classify(const WAVEFORMATEX* wf, std::wstring* desc) {
  WORD tag = wf->wFormatTag;
  WORD bits = wf->wBitsPerSample;
  WORD valid = bits;
  if (tag == WAVE_FORMAT_EXTENSIBLE && wf->cbSize >= 22) {
    const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(wf);
    valid = ext->Samples.wValidBitsPerSample ? ext->Samples.wValidBitsPerSample : bits;
    if (IsEqualGUID(ext->SubFormat, kSubtypeFloat)) tag = WAVE_FORMAT_IEEE_FLOAT;
    else if (IsEqualGUID(ext->SubFormat, kSubtypePcm)) tag = WAVE_FORMAT_PCM;
  }
  if (tag == WAVE_FORMAT_IEEE_FLOAT && bits == 32) { *desc = L"float32"; return SampleKind::Float32; }
  if (tag == WAVE_FORMAT_PCM) {
    if (bits == 16) { *desc = L"int16"; return SampleKind::Int16; }
    if (bits == 24) { *desc = L"int24-packed"; return SampleKind::Int24Packed; }
    if (bits == 32) { *desc = valid == 24 ? L"int24-in-32" : L"int32"; return SampleKind::Int32; }
  }
  wchar_t buf[64];
  swprintf(buf, 64, L"unsupported (tag=0x%04X bits=%u)", tag, bits);
  *desc = buf;
  return SampleKind::Unsupported;
}

std::wstring friendlyName(IMMDevice* dev) {
  std::wstring name;
  ComPtr<IPropertyStore> props;
  if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props))) {
    PROPVARIANT pv;
    PropVariantInit(&pv);
    if (SUCCEEDED(props->GetValue(kPkeyFriendlyName, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal)
      name = pv.pwszVal;
    PropVariantClear(&pv);
  }
  return name;
}

inline float clamp1(float x) { return x > 1.0f ? 1.0f : (x < -1.0f ? -1.0f : x); }

void convert(SampleKind kind, const float* src, BYTE* dst, size_t n) {
  switch (kind) {
    case SampleKind::Int16: {
      auto* d = reinterpret_cast<int16_t*>(dst);
      for (size_t i = 0; i < n; ++i) d[i] = static_cast<int16_t>(std::lrintf(clamp1(src[i]) * 32767.0f));
      break;
    }
    case SampleKind::Int24Packed: {
      for (size_t i = 0; i < n; ++i) {
        const int32_t v = static_cast<int32_t>(std::lrintf(clamp1(src[i]) * 8388607.0f));
        dst[3 * i + 0] = static_cast<BYTE>(v & 0xFF);
        dst[3 * i + 1] = static_cast<BYTE>((v >> 8) & 0xFF);
        dst[3 * i + 2] = static_cast<BYTE>((v >> 16) & 0xFF);
      }
      break;
    }
    case SampleKind::Int32: {
      // Covers int24-in-32 too: the valid bits are the most significant ones.
      auto* d = reinterpret_cast<int32_t*>(dst);
      for (size_t i = 0; i < n; ++i)
        d[i] = static_cast<int32_t>(std::llrint(static_cast<double>(clamp1(src[i])) * 2147483647.0));
      break;
    }
    default:
      break;
  }
}

// What open() found, for the status line.
struct OpenDiagnostics {
  bool valid = false, usedAudioClient3 = false;
  std::wstring format, note;
  UINT32 engineDefaultPeriod = 0, engineFundamentalPeriod = 0, engineMinPeriod = 0, engineMaxPeriod = 0;
  UINT32 sampleRate = 0, periodFrames = 0, bufferFrames = 0;
};

}  // namespace

struct AudioOut::Impl {
  // --- device (valid between open() and close()) ---
  ComPtr<IMMDevice> device;
  ComPtr<IAudioClient> client;
  ComPtr<IAudioRenderClient> render;
  WAVEFORMATEX* mixFormat = nullptr;
  HANDLE audioEvent = nullptr;
  HANDLE stopEvent = nullptr;
  SampleKind kind = SampleKind::Unsupported;
  // Atomics because status()/accessors may be read from the UI thread while open()/close() run.
  std::atomic<UINT32> bufferFrames{0};
  UINT32 periodFrames = 0;
  std::atomic<int> numChannels{0};
  std::atomic<float> rate{0.0f};
  std::vector<float> scratch;  // used only when the device format is not float32
  bool isOpen = false;

  // --- stream ---
  std::thread thread;
  RenderFn fn;
  std::atomic<bool> running{false};
  std::atomic<uint64_t> callbacks{0};
  std::atomic<uint64_t> glitches{0};

  // --- strings for status(), guarded (never touched inside the render loop) ---
  mutable std::mutex strMutex;
  std::wstring deviceName;
  std::wstring format;
  std::wstring error;

  CO_MTA_USAGE_COOKIE mtaCookie = nullptr;

  Impl() {
    if (FAILED(CoIncrementMTAUsage(&mtaCookie))) mtaCookie = nullptr;
    stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  }
  ~Impl() {
    if (stopEvent) CloseHandle(stopEvent);
    if (mtaCookie) CoDecrementMTAUsage(mtaCookie);
  }

  void setError(const std::wstring& e) {
    std::lock_guard<std::mutex> lk(strMutex);
    error = e;
  }

  void releaseDevice() {
    render.Reset();
    client.Reset();
    device.Reset();
    if (mixFormat) { CoTaskMemFree(mixFormat); mixFormat = nullptr; }
    if (audioEvent) { CloseHandle(audioEvent); audioEvent = nullptr; }
    scratch.clear();
    scratch.shrink_to_fit();
    bufferFrames.store(0);
    periodFrames = 0;
    numChannels.store(0);
    rate.store(0.0f);
    kind = SampleKind::Unsupported;
    isOpen = false;
  }

  HRESULT activate(ComPtr<IAudioClient>& out) {
    out.Reset();
    return device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                            reinterpret_cast<void**>(out.GetAddressOf()));
  }

  // Runs on an MTA helper thread.
  bool openMta(const std::wstring& id, std::wstring& err) {
    ComPtr<IMMDeviceEnumerator> en;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en));
    if (FAILED(hr)) { err = hrText(L"CoCreateInstance(MMDeviceEnumerator)", hr); return false; }

    hr = id.empty() ? en->GetDefaultAudioEndpoint(eRender, eConsole, &device)
                    : en->GetDevice(id.c_str(), &device);
    if (FAILED(hr)) {
      err = hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND) || hr == E_NOTFOUND
                ? std::wstring(L"No audio render device found")
                : hrText(id.empty() ? L"GetDefaultAudioEndpoint" : L"GetDevice", hr);
      return false;
    }
    const std::wstring name = friendlyName(device.Get());

    hr = activate(client);
    if (FAILED(hr)) { err = hrText(L"IMMDevice::Activate(IAudioClient)", hr); return false; }
    hr = client->GetMixFormat(&mixFormat);
    if (FAILED(hr)) { err = hrText(L"GetMixFormat", hr); return false; }

    OpenDiagnostics diag;
    kind = classify(mixFormat, &diag.format);
    if (kind == SampleKind::Unsupported) { err = L"Device mix format " + diag.format; return false; }
    rate.store(static_cast<float>(mixFormat->nSamplesPerSec));
    numChannels.store(mixFormat->nChannels);

    bool initialized = false;
    // Preferred: IAudioClient3 low-latency shared stream at the engine's minimum period.
    {
      ComPtr<IAudioClient3> c3;
      if (SUCCEEDED(client.As(&c3))) {
        UINT32 def = 0, fund = 0, mn = 0, mx = 0;
        hr = c3->GetSharedModeEnginePeriod(mixFormat, &def, &fund, &mn, &mx);
        if (SUCCEEDED(hr)) {
          diag.engineDefaultPeriod = def;
          diag.engineFundamentalPeriod = fund;
          diag.engineMinPeriod = mn;
          diag.engineMaxPeriod = mx;
          hr = c3->InitializeSharedAudioStream(AUDCLNT_STREAMFLAGS_EVENTCALLBACK, mn, mixFormat, nullptr);
          if (SUCCEEDED(hr)) {
            initialized = true;
          } else if (hr == AUDCLNT_E_ENGINE_PERIODICITY_LOCKED) {
            // Another stream fixed the engine period; join it at that period.
            WAVEFORMATEX* curFmt = nullptr;
            UINT32 cur = 0;
            ComPtr<IAudioClient> fresh;
            if (SUCCEEDED(c3->GetCurrentSharedModeEnginePeriod(&curFmt, &cur)) && SUCCEEDED(activate(fresh))) {
              ComPtr<IAudioClient3> f3;
              if (SUCCEEDED(fresh.As(&f3)) &&
                  SUCCEEDED(f3->InitializeSharedAudioStream(AUDCLNT_STREAMFLAGS_EVENTCALLBACK, cur, mixFormat, nullptr))) {
                client = fresh;
                c3 = f3;
                initialized = true;
                diag.note = L"engine period locked by another stream; using current period";
              }
            }
            if (curFmt) CoTaskMemFree(curFmt);
          }
          if (initialized) {
            WAVEFORMATEX* curFmt = nullptr;
            UINT32 cur = 0;
            if (SUCCEEDED(c3->GetCurrentSharedModeEnginePeriod(&curFmt, &cur))) periodFrames = cur;
            if (curFmt) CoTaskMemFree(curFmt);
            if (periodFrames == 0) periodFrames = mn;
            diag.usedAudioClient3 = true;
          } else {
            diag.note = hrText(L"InitializeSharedAudioStream", hr) + L"; falling back to IAudioClient::Initialize";
          }
        } else {
          diag.note = hrText(L"GetSharedModeEnginePeriod", hr) + L"; using IAudioClient::Initialize";
        }
      } else {
        diag.note = L"IAudioClient3 not available; using IAudioClient::Initialize";
      }
    }

    if (!initialized) {
      // A client whose Initialize* failed may not be re-initialized: start fresh.
      hr = activate(client);
      if (FAILED(hr)) { err = hrText(L"IMMDevice::Activate(IAudioClient)", hr); return false; }
      const REFERENCE_TIME kBuffer = 100000;  // 10 ms
      hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, kBuffer, 0, mixFormat, nullptr);
      if (FAILED(hr)) { err = hrText(L"IAudioClient::Initialize", hr); return false; }
      REFERENCE_TIME defPeriod = 0, minPeriod = 0;
      if (SUCCEEDED(client->GetDevicePeriod(&defPeriod, &minPeriod)))
        periodFrames = static_cast<UINT32>((defPeriod * mixFormat->nSamplesPerSec + 5000000) / 10000000);
    }

    audioEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!audioEvent) { err = L"CreateEvent failed"; return false; }
    hr = client->SetEventHandle(audioEvent);
    if (FAILED(hr)) { err = hrText(L"SetEventHandle", hr); return false; }
    UINT32 bufSize = 0;
    hr = client->GetBufferSize(&bufSize);
    if (FAILED(hr)) { err = hrText(L"GetBufferSize", hr); return false; }
    bufferFrames.store(bufSize);
    hr = client->GetService(IID_PPV_ARGS(&render));
    if (FAILED(hr)) { err = hrText(L"GetService(IAudioRenderClient)", hr); return false; }

    if (kind != SampleKind::Float32) scratch.assign(static_cast<size_t>(bufSize) * mixFormat->nChannels, 0.0f);

    diag.valid = true;
    diag.sampleRate = mixFormat->nSamplesPerSec;
    diag.periodFrames = periodFrames;
    diag.bufferFrames = bufSize;
    {
      std::lock_guard<std::mutex> lk(strMutex);
      deviceName = name;
      format = diag.format + (diag.usedAudioClient3 ? L", low-latency shared" : L", shared") +
               (diag.note.empty() ? L"" : L" (" + diag.note + L")");
    }
    isOpen = true;
    return true;
  }

  // ------------------------------------------------------------------ render thread
  void threadMain(std::promise<std::wstring> ready) {
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    DWORD taskIndex = 0;
    HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIndex);

    // Pre-fill the whole buffer with silence, then start the stream.
    HRESULT hr = client->Reset();  // drop any stale data from a previous run (S_FALSE/NOT_STOPPED harmless)
    BYTE* data = nullptr;
    const UINT32 bufFrames = bufferFrames.load();
    hr = render->GetBuffer(bufFrames, &data);
    if (SUCCEEDED(hr)) hr = render->ReleaseBuffer(bufFrames, AUDCLNT_BUFFERFLAGS_SILENT);
    if (SUCCEEDED(hr)) hr = client->Start();
    if (FAILED(hr)) {
      ready.set_value(hrText(L"Stream start", hr));
      if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
      if (SUCCEEDED(coHr)) CoUninitialize();
      return;
    }
    running.store(true, std::memory_order_release);
    ready.set_value(std::wstring());

    // Hot-loop locals.
    IAudioClient* const ac = client.Get();
    IAudioRenderClient* const rc = render.Get();
    const int ch = numChannels.load();
    const SampleKind k = kind;
    float* const scr = scratch.empty() ? nullptr : scratch.data();
    const RenderFn& render_fn = fn;
    // If the buffer holds >= 2 periods, finding it empty on wake-up means the engine starved.
    const bool detectUnderrun = periodFrames > 0 && bufFrames >= 2 * periodFrames;
    const double periodMs = periodFrames > 0 ? 1000.0 * periodFrames / static_cast<double>(rate.load()) : 10.0;
    const DWORD timeoutMs = static_cast<DWORD>(std::max(200.0, periodMs * 20.0));
    HANDLE handles[2] = {stopEvent, audioEvent};
    HRESULT fatal = S_OK;
    bool first = true;

    for (;;) {
      const DWORD w = WaitForMultipleObjects(2, handles, FALSE, timeoutMs);
      if (w == WAIT_OBJECT_0) break;  // stop requested
      if (w == WAIT_TIMEOUT) { glitches.fetch_add(1, std::memory_order_relaxed); continue; }
      if (w != WAIT_OBJECT_0 + 1) { fatal = HRESULT_FROM_WIN32(GetLastError()); break; }

      UINT32 padding = 0;
      hr = ac->GetCurrentPadding(&padding);
      if (FAILED(hr)) {
        if (isDeviceLost(hr)) { fatal = hr; break; }
        glitches.fetch_add(1, std::memory_order_relaxed);
        continue;
      }
      const UINT32 frames = bufFrames - padding;
      if (frames == 0) continue;
      if (detectUnderrun && padding == 0 && !first) glitches.fetch_add(1, std::memory_order_relaxed);
      first = false;

      BYTE* buf = nullptr;
      hr = rc->GetBuffer(frames, &buf);
      if (FAILED(hr)) {
        if (isDeviceLost(hr)) { fatal = hr; break; }
        glitches.fetch_add(1, std::memory_order_relaxed);
        continue;
      }
      if (k == SampleKind::Float32) {
        render_fn(reinterpret_cast<float*>(buf), static_cast<int>(frames), ch);
      } else {
        render_fn(scr, static_cast<int>(frames), ch);
        convert(k, scr, buf, static_cast<size_t>(frames) * ch);
      }
      hr = rc->ReleaseBuffer(frames, 0);
      if (FAILED(hr)) {
        if (isDeviceLost(hr)) { fatal = hr; break; }
        glitches.fetch_add(1, std::memory_order_relaxed);
      }
      callbacks.fetch_add(1, std::memory_order_relaxed);
    }

    ac->Stop();
    running.store(false, std::memory_order_release);
    if (FAILED(fatal)) {
      setError(isDeviceLost(fatal) ? hrText(L"Audio device lost (unplugged or reconfigured); render", fatal)
                                   : hrText(L"Render loop wait", fatal));
    }
    if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
    if (SUCCEEDED(coHr)) CoUninitialize();
  }
};

AudioOut::AudioOut() : impl_(std::make_unique<Impl>()) {}

AudioOut::~AudioOut() { close(); }

std::vector<AudioDevice> AudioOut::devices() {
  std::vector<AudioDevice> out;
  runInMta([&out] {
    ComPtr<IMMDeviceEnumerator> en;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en)))) return;
    ComPtr<IMMDeviceCollection> coll;
    if (FAILED(en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &coll))) return;
    UINT n = 0;
    coll->GetCount(&n);
    for (UINT i = 0; i < n; ++i) {
      ComPtr<IMMDevice> dev;
      if (FAILED(coll->Item(i, &dev))) continue;
      LPWSTR id = nullptr;
      if (FAILED(dev->GetId(&id))) continue;
      AudioDevice info;
      info.id = id;
      CoTaskMemFree(id);
      info.name = friendlyName(dev.Get());
      if (info.name.empty()) info.name = info.id;
      out.push_back(std::move(info));
    }
  });
  return out;
}

bool AudioOut::open(const std::wstring& deviceId, std::wstring* error) {
  close();
  Impl& d = *impl_;
  d.setError(L"");
  std::wstring err;
  bool ok = false;
  runInMta([&] {
    ok = d.openMta(deviceId, err);
    if (!ok) d.releaseDevice();
  });
  if (!ok) {
    d.setError(err);
    std::lock_guard<std::mutex> lk(d.strMutex);
    d.deviceName.clear();
  }
  if (error) *error = err;
  return ok;
}

bool AudioOut::start(RenderFn fn, std::wstring* error) {
  stop();  // also joins a thread that exited on its own (device lost)
  Impl& d = *impl_;
  std::wstring err;
  if (!d.isOpen) err = L"Audio device not open";
  else if (!fn) err = L"No render function";
  if (!err.empty()) {
    d.setError(err);
    if (error) *error = err;
    return false;
  }
  d.fn = std::move(fn);
  d.callbacks.store(0);
  d.glitches.store(0);
  d.setError(L"");
  ResetEvent(d.stopEvent);

  std::promise<std::wstring> ready;
  std::future<std::wstring> fut = ready.get_future();
  d.thread = std::thread(&Impl::threadMain, &d, std::move(ready));
  err = fut.get();
  if (!err.empty()) {
    d.thread.join();
    d.setError(err);
    if (error) *error = err;
    return false;
  }
  if (error) error->clear();
  return true;
}

void AudioOut::stop() {
  Impl& d = *impl_;
  if (d.thread.joinable()) {
    SetEvent(d.stopEvent);
    d.thread.join();
  }
  d.running.store(false);
}

void AudioOut::close() {
  if (!impl_) return;
  stop();
  Impl& d = *impl_;
  if (d.isOpen || d.client || d.device || d.mixFormat) runInMta([&d] { d.releaseDevice(); });
  d.fn = nullptr;
}

float AudioOut::sampleRate() const { return impl_->rate.load(); }
int AudioOut::channels() const { return impl_->numChannels.load(); }
int AudioOut::maxFrames() const { return static_cast<int>(impl_->bufferFrames.load()); }

AudioStatus AudioOut::status() const {
  const Impl& d = *impl_;
  AudioStatus s;
  s.running = d.running.load(std::memory_order_acquire);
  s.sampleRate = d.rate.load();
  s.channels = d.numChannels.load();
  s.bufferFrames = static_cast<int>(d.bufferFrames.load());
  s.periodFrames = static_cast<int>(d.periodFrames);
  s.callbacks = d.callbacks.load(std::memory_order_relaxed);
  s.glitches = d.glitches.load(std::memory_order_relaxed);
  std::lock_guard<std::mutex> lk(d.strMutex);
  s.deviceName = d.deviceName;
  s.format = d.format;
  s.error = d.error;
  return s;
}

}  // namespace alembic::win
