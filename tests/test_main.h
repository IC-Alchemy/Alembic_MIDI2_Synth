#pragma once
// Tiny test harness: TEST(name) { CHECK(cond); } and a main in test_main.cpp.
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace t {
struct Case {
  const char* name;
  std::function<void()> fn;
};
inline std::vector<Case>& cases() {
  static std::vector<Case> c;
  return c;
}
inline int& failures() {
  static int f = 0;
  return f;
}
struct Reg {
  Reg(const char* n, std::function<void()> f) { cases().push_back({n, std::move(f)}); }
};
}  // namespace t

#define T_CAT2(a, b) a##b
#define T_CAT(a, b) T_CAT2(a, b)
#define TEST(name)                                       \
  static void name();                                    \
  static t::Reg T_CAT(reg_, name)(#name, name);          \
  static void name()
#define CHECK(cond)                                                                 \
  do {                                                                              \
    if (!(cond)) {                                                                  \
      std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                 \
      ++t::failures();                                                              \
    }                                                                               \
  } while (0)
#define CHECK_MSG(cond, ...)                                                        \
  do {                                                                              \
    if (!(cond)) {                                                                  \
      std::printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond);                 \
      std::printf(__VA_ARGS__);                                                     \
      std::printf("\n");                                                            \
      ++t::failures();                                                              \
    }                                                                               \
  } while (0)
