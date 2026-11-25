#include <cstring>

#include "test_main.h"

int main(int argc, char** argv) {
  const char* filter = argc > 1 ? argv[1] : nullptr;
  int run = 0;
  for (auto& c : t::cases()) {
    if (filter && !std::strstr(c.name, filter)) continue;
    const int before = t::failures();
    c.fn();
    ++run;
    std::printf("%s %s\n", t::failures() == before ? "ok  " : "FAIL", c.name);
  }
  std::printf("%d tests, %d failures\n", run, t::failures());
  return t::failures() ? 1 : 0;
}
