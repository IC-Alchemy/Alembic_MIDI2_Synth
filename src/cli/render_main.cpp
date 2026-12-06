// alembic-render: plays a preset or a patch file offline and writes a WAV.
// Portable (no Windows APIs), so presets can be auditioned and checked on any
// machine, and the module table in the README comes from --modules.
//
//   alembic-render --list
//   alembic-render --modules
//   alembic-render --preset "Funk Clav" -o clav.wav
//   alembic-render --preset "Opal Strata" --pressure 0.8 --summary
//   alembic-render --patch my.alembic.json --notes 48,55,60 --hold 3 --tail 4 -o out.wav
//   alembic-render --preset 1 --arp 0.25 --notes 60,64,67,72 -o arp.wav

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "core/engine.h"
#include "core/patch.h"
#include "host/presets.h"

using namespace alembic;

namespace {

void usage() {
  std::puts(
      "alembic-render: render an Alembic preset or patch to a WAV file\n"
      "\n"
      "  --list                 list the factory presets\n"
      "  --modules              print every module and the rpDSPx86 code inside it (Markdown)\n"
      "  --preset NAME|INDEX    factory preset to play (default 0)\n"
      "  --patch FILE           a saved .alembic.json patch instead\n"
      "  --notes N,N,...        MIDI notes (default 48,55,60,64)\n"
      "  --channels LIST       MIDI channels, e.g. 1,2 or 1-8 (default 1)\n"
      "  --velocity V           0..1 (default 0.75)\n"
      "  --pressure V           MIDI 2.0 poly pressure for each note, 0..1\n"
      "  --arp SECONDS          start each note this long after the last (default 0: a chord)\n"
      "  --hold SECONDS         how long the last note is held (default 2)\n"
      "  --tail SECONDS         time after release (default 3)\n"
      "  --rate HZ              sample rate (default 48000)\n"
      "  --summary              print peak, RMS, CPU and voices when done\n"
      "  -o FILE                output WAV (32-bit float stereo); omit to only print the summary");
}

bool writeWav(const std::string& path, const std::vector<float>& interleaved, int rate) {
  std::ofstream f(path, std::ios::binary);
  if (!f) return false;
  auto u32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
  auto u16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
  const uint32_t dataBytes = uint32_t(interleaved.size() * sizeof(float));
  f.write("RIFF", 4);
  u32(36 + dataBytes);
  f.write("WAVEfmt ", 8);
  u32(16);
  u16(3);  // IEEE float
  u16(2);
  u32(uint32_t(rate));
  u32(uint32_t(rate) * 8);
  u16(8);
  u16(32);
  f.write("data", 4);
  u32(dataBytes);
  f.write(reinterpret_cast<const char*>(interleaved.data()), std::streamsize(dataBytes));
  return bool(f);
}

const char* rateName(const ModuleDef& d) {
  if (d.rateSelectable) return "voice or global";
  return d.rate == Rate::Voice ? "voice" : "global";
}

void printModules() {
  std::puts("| Category | Module | Type | Runs | rpDSPx86 inside |");
  std::puts("|---|---|---|---|---|");
  for (const char* cat : {"I/O", "Sources", "Physical", "Filters", "Shapers", "Envelopes", "Modulation", "Utility",
                          "Sequencing", "Effects", "Dynamics"}) {
    for (const auto& d : moduleRegistry()) {
      if (d.category != cat) continue;
      std::printf("| %s | %s | `%s` | %s | %s |\n", cat, d.name.c_str(), d.type.c_str(), rateName(d), d.wraps.c_str());
    }
  }
  size_t listed = 0;
  for (const auto& d : moduleRegistry())
    for (const char* cat : {"I/O", "Sources", "Physical", "Filters", "Shapers", "Envelopes", "Modulation", "Utility",
                            "Sequencing", "Effects", "Dynamics"})
      if (d.category == cat) ++listed;
  if (listed != moduleRegistry().size())
    std::fprintf(stderr, "warning: %zu modules have an unlisted category\n", moduleRegistry().size() - listed);
}

std::vector<int> parseNotes(const std::string& s) {
  std::vector<int> out;
  std::stringstream ss(s);
  std::string tok;
  while (std::getline(ss, tok, ',')) {
    char* end = nullptr;
    const long n = std::strtol(tok.c_str(), &end, 10);
    if (end != tok.c_str() && n >= 0 && n <= 127) out.push_back(int(n));
  }
  return out;
}

std::vector<uint8_t> parseChannels(std::string_view list) {
  auto channel = [](std::string_view token) {
    if (token.empty()) return 0;
    int value = 0;
    const char* end = token.data() + token.size();
    const auto parsed = std::from_chars(token.data(), end, value);
    return parsed.ec == std::errc{} && parsed.ptr == end && value >= 1 && value <= 16 ? value : 0;
  };
  std::vector<uint8_t> out;
  for (;;) {
    const auto comma = list.find(',');
    const auto item = list.substr(0, comma);
    const auto dash = item.find('-');
    const int first = channel(item.substr(0, dash));
    const int last = dash == item.npos ? first : channel(item.substr(dash + 1));
    if (!first || last < first) return {};
    for (int ch = first; ch <= last; ++ch) {
      const auto midiChannel = uint8_t(ch - 1);
      if (std::find(out.begin(), out.end(), midiChannel) == out.end()) out.push_back(midiChannel);
    }
    if (comma == list.npos) return out;
    list.remove_prefix(comma + 1);
  }
}

}  // namespace

int main(int argc, char** argv) {
  std::string presetArg = "0", patchFile, outFile, notesArg = "48,55,60,64";
  std::string channelsArg = "1";
  double velocity = 0.75, pressure = 0, arp = 0, hold = 2, tail = 3;
  int rate = 48000;
  bool summary = false;

  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    auto next = [&]() -> std::string {
      if (i + 1 >= argc) {
        std::fprintf(stderr, "%s needs a value\n", a.c_str());
        std::exit(2);
      }
      return argv[++i];
    };
    if (a == "--list") {
      const auto presets = factoryPatches(FactorySet::All);
      for (size_t p = 0; p < presets.size(); ++p) {
        std::printf("%2zu  %-18s %zu modules\n", p, presets[p].name.c_str(), presets[p].modules.size());
      }
      return 0;
    } else if (a == "--modules") {
      printModules();
      return 0;
    } else if (a == "--preset") {
      presetArg = next();
    } else if (a == "--patch") {
      patchFile = next();
    } else if (a == "--notes") {
      notesArg = next();
    } else if (a == "--channels") {
      channelsArg = next();
    } else if (a == "--velocity") {
      velocity = std::atof(next().c_str());
    } else if (a == "--pressure") {
      const std::string value = next();
      char* end = nullptr;
      pressure = std::strtod(value.c_str(), &end);
      if (end == value.c_str() || *end || !std::isfinite(pressure) || pressure < 0 || pressure > 1) {
        std::fprintf(stderr, "invalid pressure: \"%s\" (expected 0..1)\n", value.c_str());
        return 2;
      }
    } else if (a == "--arp") {
      arp = std::atof(next().c_str());
    } else if (a == "--hold") {
      hold = std::atof(next().c_str());
    } else if (a == "--tail") {
      tail = std::atof(next().c_str());
    } else if (a == "--rate") {
      rate = std::atoi(next().c_str());
    } else if (a == "--summary") {
      summary = true;
    } else if (a == "-o") {
      outFile = next();
    } else if (a == "-h" || a == "--help") {
      usage();
      return 0;
    } else {
      std::fprintf(stderr, "unknown option %s\n\n", a.c_str());
      usage();
      return 2;
    }
  }
  const auto channels = parseChannels(channelsArg);
  if (channels.empty()) {
    std::fprintf(stderr, "invalid MIDI channels: \"%s\" (expected channels or ascending ranges in 1-16)\n",
                 channelsArg.c_str());
    return 2;
  }
  if (rate < 8000 || rate > 384000) {
    std::fprintf(stderr, "sample rate %d is out of range\n", rate);
    return 2;
  }
  if (outFile.empty()) summary = true;

  Patch patch;
  if (!patchFile.empty()) {
    std::ifstream f(patchFile, std::ios::binary);
    if (!f) {
      std::fprintf(stderr, "can't open %s\n", patchFile.c_str());
      return 1;
    }
    std::stringstream ss;
    ss << f.rdbuf();
    std::string err;
    const Json j = Json::parse(ss.str(), &err);
    if (!err.empty()) {
      std::fprintf(stderr, "%s: %s\n", patchFile.c_str(), err.c_str());
      return 1;
    }
    std::vector<std::string> problems;
    patch = Patch::fromJson(j, &problems);
    for (const auto& p : problems) std::fprintf(stderr, "%s: %s\n", patchFile.c_str(), p.c_str());
  } else {
    const auto presets = factoryPatches(FactorySet::All);
    char* end = nullptr;
    const long idx = std::strtol(presetArg.c_str(), &end, 10);
    int found = -1;
    if (end && *end == 0 && idx >= 0 && size_t(idx) < presets.size()) found = int(idx);
    for (size_t p = 0; found < 0 && p < presets.size(); ++p)
      if (presets[p].name == presetArg) found = int(p);
    if (found < 0) {
      std::fprintf(stderr, "no preset \"%s\" (try --list)\n", presetArg.c_str());
      return 1;
    }
    patch = presets[size_t(found)];
  }

  const std::vector<int> notes = parseNotes(notesArg);
  if (notes.empty()) {
    std::fprintf(stderr, "no notes to play\n");
    return 2;
  }

  constexpr int kChunk = 256;
  Engine e;
  e.prepare(float(rate), kChunk);
  e.loadPatch(patch);

  std::vector<float> l(kChunk), r(kChunk), out;
  double peak = 0, sum = 0;
  size_t count = 0;
  bool finite = true;
  auto run = [&](double seconds) {
    const long frames = std::lround(seconds * rate);
    for (long done = 0; done < frames;) {
      const int n = int(std::min<long>(kChunk, frames - done));
      e.process(l.data(), r.data(), n);
      for (int i = 0; i < n; ++i) {
        const float a = l[size_t(i)], b = r[size_t(i)];
        if (!std::isfinite(a) || !std::isfinite(b)) finite = false;
        peak = std::max(peak, double(std::max(std::fabs(a), std::fabs(b))));
        sum += 0.5 * (double(a) * a + double(b) * b);
        ++count;
        if (!outFile.empty()) {
          out.push_back(a);
          out.push_back(b);
        }
      }
      done += n;
    }
  };

  const uint16_t vel16 = uint16_t(std::clamp(velocity, 0.0, 1.0) * 65535.0);
  const uint32_t pressure32 = uint32_t(std::llround(pressure * 4294967295.0));
  auto send = [&](Ump packet) {
    // Like clip playback, offline notes need no connected MIDI device.
    packet.source = kSourceMidiClip;
    if (!e.sendUmp(packet)) {
      std::fprintf(stderr, "too many notes queued for one render block\n");
      std::exit(2);
    }
  };
  run(0.02);
  for (int n : notes) {
    for (uint8_t ch : channels) {
      send(m2NoteOn(ch, uint8_t(n), vel16));
      if (pressure32 > 0) send(m2PolyPressure(ch, uint8_t(n), pressure32));
    }
    if (arp > 0) run(arp);
  }
  run(hold);
  for (int n : notes)
    for (uint8_t ch : channels) send(m2NoteOff(ch, uint8_t(n)));
  run(tail);

  if (!outFile.empty() && !writeWav(outFile, out, rate)) {
    std::fprintf(stderr, "can't write %s\n", outFile.c_str());
    return 1;
  }
  if (summary) {
    std::printf("%s: %.2f s, peak %.3f (%.1f dBFS), rms %.4f, cpu peak %.1f%%, voices still sounding %d%s\n",
                patch.name.c_str(), double(count) / rate, peak, 20 * std::log10(std::max(peak, 1e-9)),
                std::sqrt(sum / double(std::max<size_t>(count, 1))), 100.0 * e.cpuPeak(), e.activeVoices(),
                finite ? "" : "  NON-FINITE OUTPUT");
  }
  return finite ? 0 : 1;
}
