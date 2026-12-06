#pragma once
// <windows.h> without min/max macros, the process-wide QPC microsecond clock
// and UTF-8 <-> UTF-16 helpers. (rpDSPx86's dark_reverb.h uses `near` and `far`
// as names, which <windows.h> defines away; only modules_fx.cpp includes it and
// that file never sees <windows.h>.)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <string>

namespace alembic::win {

inline int64_t qpcFrequency() {
  static const int64_t f = [] {
    LARGE_INTEGER li;
    QueryPerformanceFrequency(&li);
    return static_cast<int64_t>(li.QuadPart);
  }();
  return f;
}

inline int64_t qpcEpoch() {
  static const int64_t e = [] {
    LARGE_INTEGER li;
    QueryPerformanceCounter(&li);
    return static_cast<int64_t>(li.QuadPart);
  }();
  return e;
}

// A raw QPC value (Windows MIDI Services timestamps are QPC based) as µs since start.
inline uint64_t qpcToMicros(int64_t ticks) {
  const int64_t d = ticks - qpcEpoch();
  if (d <= 0) return 0;
  const int64_t f = qpcFrequency();
  return static_cast<uint64_t>((d / f) * 1000000 + ((d % f) * 1000000) / f);
}

inline uint64_t nowMicros() {
  LARGE_INTEGER li;
  QueryPerformanceCounter(&li);
  return qpcToMicros(static_cast<int64_t>(li.QuadPart));
}

inline std::wstring widen(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
  std::wstring w(size_t(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
  return w;
}

inline std::string narrow(const std::wstring& w) {
  if (w.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
  std::string s(size_t(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), n, nullptr, nullptr);
  return s;
}

}  // namespace alembic::win
