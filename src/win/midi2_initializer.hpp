// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License
// ============================================================================
// Adapted (trimmed) from the Windows MIDI Services App SDK bootstrapper,
// src/app-sdk/client-initialization-redist/Microsoft.Windows.Devices.Midi2.Initialization.hpp
// (https://github.com/microsoft/MIDI, tag rc-4). Further information: https://aka.ms/midi
//
// MIT License
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.
// ============================================================================
//
// How it works: the centrally installed "Desktop App SDK Runtime"
// (C:\Program Files\Windows MIDI Services\Desktop App SDK Runtime\Microsoft.Windows.Devices.Midi2.dll)
// registers ONE classic COM class, MidiClientInitializer. Creating it loads the runtime
// DLL in-process and installs Detours hooks on the Ro* activation functions so every
// Microsoft.Windows.Devices.Midi2.* WinRT class resolves to that DLL. No DLL next to
// the exe, no activatableClass manifest entries. Keep the object alive for as long as
// any Midi2 WinRT object exists; release it last (hooks are removed on final release).

#pragma once

#include <combaseapi.h>
#include <windows.h>

#include <string>

namespace alembic::win::midi_detail::sdkinit {

enum MidiAppSDKPlatform { Platform_x64 = 1, Platform_Arm64X = 4 };

struct __declspec(uuid("8087b303-d551-bce2-1ead-a2500d50c580")) IMidiClientInitializer : ::IUnknown {
  STDMETHOD(GetInstalledWindowsMidiServicesSdkVersion)(MidiAppSDKPlatform* buildPlatform, USHORT* versionMajor,
                                                       USHORT* versionMinor, USHORT* versionPatch,
                                                       LPWSTR* buildSource, LPWSTR* versionName,
                                                       LPWSTR* versionFullString) = 0;
  STDMETHOD(EnsureServiceAvailable)() = 0;
};

struct __declspec(uuid("c3263827-c3b0-bdbd-2500-ce63a3f3f2c3")) MidiClientInitializerUuid {};

// Implemented by the in-box MIDI service transport; its presence means MidiSrv is installed.
struct __declspec(uuid("2BA15E4E-5417-4A66-85B8-2B2260EFBC84")) MidiSrvTransportUuid : ::IUnknown {};

class MidiDesktopAppSdkInitializer {
 public:
  MidiDesktopAppSdkInitializer() = default;
  MidiDesktopAppSdkInitializer(const MidiDesktopAppSdkInitializer&) = delete;
  MidiDesktopAppSdkInitializer& operator=(const MidiDesktopAppSdkInitializer&) = delete;
  ~MidiDesktopAppSdkInitializer() { ShutdownSdkRuntime(); }

  // COM/WinRT must already be initialised on the calling thread.
  static HRESULT IsServiceInstalled() {
    IUnknown* p = nullptr;
    const HRESULT hr = CoCreateInstance(__uuidof(MidiSrvTransportUuid), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&p));
    if (SUCCEEDED(hr) && p) p->Release();
    return hr;
  }

  HRESULT InitializeSdkRuntime() {
    if (m_initializer) return S_FALSE;
    const HRESULT hr = CoCreateInstance(__uuidof(MidiClientInitializerUuid), nullptr,
                                        CLSCTX_INPROC_SERVER | CLSCTX_FROM_DEFAULT_CONTEXT,
                                        __uuidof(IMidiClientInitializer), reinterpret_cast<void**>(&m_initializer));
    if (FAILED(hr)) m_initializer = nullptr;
    return hr;
  }

  // Demand-starts MidiSrv and waits until it has enumerated endpoints.
  HRESULT EnsureServiceAvailable() {
    return m_initializer ? m_initializer->EnsureServiceAvailable() : E_NOT_VALID_STATE;
  }

  // Returns e.g. L"1.0.17-rc.4.25" or empty.
  std::wstring InstalledSdkVersion() {
    std::wstring out;
    if (!m_initializer) return out;
    LPWSTR full = nullptr;
    if (SUCCEEDED(m_initializer->GetInstalledWindowsMidiServicesSdkVersion(nullptr, nullptr, nullptr, nullptr, nullptr,
                                                                           nullptr, &full)) &&
        full) {
      out = full;
    }
    if (full) CoTaskMemFree(full);
    return out;
  }

  void ShutdownSdkRuntime() {
    if (m_initializer) {
      m_initializer->Release();
      m_initializer = nullptr;
    }
  }

  bool IsInitialized() const { return m_initializer != nullptr; }

 private:
  IMidiClientInitializer* m_initializer{nullptr};
};

}  // namespace alembic::win::midi_detail::sdkinit
