// The MIDI monitor: UMP decoding, categories, the packet log, live statistics,
// the Instrument's tap, and the engine views the Monitor page reads.
#include <atomic>
#include <cmath>
#include <string>
#include <thread>
#include <vector>

#include "core/engine.h"
#include "core/midi_monitor.h"
#include "core/patch.h"
#include "core/ump_text.h"
#include "host/instrument.h"
#include "test_main.h"

using namespace alembic;
using namespace alembic::monitor;

namespace {

Ump m1(uint8_t status, uint8_t d1, uint8_t d2, uint8_t group = 0) {
  Ump p;
  p.w[0] = (0x2u << 28) | (uint32_t(group) << 24) | (uint32_t(status) << 16) | (uint32_t(d1) << 8) | d2;
  p.words = 1;
  return p;
}

}  // namespace

TEST(monitor_decodes_midi1_and_midi2_packets) {
  // The Launchpad's poly aftertouch, as in the monitor screenshot: 20A12677.
  const Ump pp = m1(0xA1, 38, 119);
  CHECK(umpHex(pp) == "20A12677");
  CHECK(umpTypeName(pp) == "M1 PolyPressure");
  CHECK_MSG(umpDescribe(pp) == "G0 Ch2 PolyPressure n=38 (D2) 119 (93.7%)", "%s", umpDescribe(pp).c_str());
  CHECK(umpDescribe(m1(0x81, 38, 0)) == "G0 Ch2 NoteOff n=38 (D2) vel=0");

  const Ump on = m2NoteOn(0, 60, 0xC000);
  CHECK(umpTypeName(on) == "M2 NoteOn");
  CHECK(umpHex(on) == "40903C00 C0000000");
  CHECK_MSG(umpDescribe(on).find("NoteOn n=60 (C4) vel=0xC000 (75.0%)") != std::string::npos, "%s",
            umpDescribe(on).c_str());
  CHECK(umpDescribe(m2PitchBend(2, 0x80000000u)).find("PitchBend 0x80000000 (+0.00000)") != std::string::npos);
  CHECK(umpTypeName(umpSystem(0xF8)) == "System");
  CHECK(umpDescribe(umpSystem(0xF8)) == "G0 TimingClock");
  CHECK(midiNoteName(38) == "D2");
}

TEST(monitor_categories_follow_message_types) {
  CHECK(categorize(m1(0x90, 60, 100)) == kCatNotes);
  CHECK(categorize(m1(0xA0, 60, 100)) == kCatPressure);
  CHECK(categorize(m1(0xD0, 60, 0)) == kCatPressure);
  CHECK(categorize(m1(0xB0, 1, 64)) == kCatCC);
  CHECK(categorize(m1(0xE0, 0, 64)) == kCatPB);
  CHECK(categorize(m1(0xC0, 5, 0)) == kCatProgram);
  CHECK(categorize(m2NoteOn(0, 60, 1)) == kCatNotes);
  CHECK(categorize(m2PolyPressure(0, 60, 1)) == kCatPressure);
  CHECK(categorize(m2Controller(true, 0, 0, 7, 1)) == kCatCC);
  CHECK(categorize(m2PerNoteBend(0, 60, 1)) == kCatPerNote);
  CHECK(categorize(m2PerNoteMgmt(0, 60, true, false)) == kCatPerNote);
  CHECK(categorize(umpSystem(0xFA)) == kCatSystem);
  Ump sx;
  sx.w[0] = 0x30017E00;
  sx.words = 2;
  CHECK(categorize(sx) == kCatSysEx);
  Ump stream;
  stream.w[0] = 0xF0010101;
  stream.words = 4;
  CHECK(categorize(stream) == kCatStream);
  Ump flex;
  flex.w[0] = 0xD0100000;
  flex.words = 4;
  CHECK(categorize(flex) == kCatFlex);
  Ump noop;
  CHECK(categorize(noop) == kCatUtility);
}

TEST(monitor_log_keeps_the_newest_20000_and_filters) {
  Monitor m;
  for (int i = 0; i < 25000; ++i) {
    Ump p = (i % 5 == 0) ? m1(0xB0, 7, 1) : m1(0xA0, 60, uint8_t(i & 0x7F));
    p.timeMicros = uint64_t(i) * 100;
    m.ingest(p, 0.0);
  }
  CHECK(m.log.stored() == 25000);
  CHECK(m.log.buffered() == Log::kCap);
  CHECK(m.log.filtered().size() == Log::kCap);
  CHECK(m.log.filtered().front() == m.log.oldestSeq());
  CHECK(m.log.at(m.log.filtered().back()).deltaUs == 100);
  CHECK(m.live.total == 25000);
  CHECK(m.live.mt2 == 25000);
  CHECK(m.live.cat[kCatCC] == 5000);
  CHECK(m.live.cat[kCatPressure] == 20000);

  // Only CC: one in five of the buffered packets.
  for (bool& on : m.log.catOn) on = false;
  m.log.catOn[kCatCC] = true;
  m.log.rebuildFilter();
  CHECK(m.log.filtered().size() == Log::kCap / 5);
  for (uint64_t s : m.log.filtered()) CHECK(m.log.at(s).cat == kCatCC);

  // Paused: counted as skipped, not stored; statistics still count.
  m.log.paused = true;
  m.ingest(m1(0xB0, 7, 2), 0.0);
  CHECK(m.log.stored() == 25000);
  CHECK(m.log.skipped == 1);
  CHECK(m.live.total == 25001);

  m.log.clear();
  CHECK(m.log.stored() == 0);
  CHECK(m.log.filtered().empty());
}

TEST(monitor_live_state_tracks_controllers_bend_and_pressure) {
  Monitor m;
  m.ingest(m1(0xB2, 74, 127), 1.0);                     // CC74 = max on ch3
  m.ingest(m2ControlChange(0, 1, 0x80000000u), 1.0);    // CC1 half on ch1
  m.ingest(m1(0xE3, 0x00, 0x60), 1.0);                  // bend up on ch4
  m.ingest(m2PitchBend(5, 0), 1.0);                     // full down on ch6
  m.ingest(m2ChannelPressure(7, 0xFFFFFFFFu), 1.0);     // full on ch8
  m.ingest(m1(0xD1, 64, 0), 1.0);                       // about half on ch2
  CHECK(m.live.cc[74].seen && m.live.cc[74].m1 && m.live.cc[74].value == 0xFFFFFFFFu && m.live.cc[74].ch == 2);
  CHECK(m.live.cc[1].seen && !m.live.cc[1].m1 && m.live.cc[1].value == 0x80000000u);
  CHECK(m.live.pitchBend[3] > 0.4f);
  CHECK(m.live.pitchBend[5] == -1.f);
  CHECK(m.live.chanPressure[7] == 1.f);
  CHECK(std::fabs(m.live.chanPressure[1] - 0.504f) < 0.01f);
  CHECK(m.live.mt4 == 3 && m.live.mt2 == 3);
  CHECK(m.live.chFlash[2] == 1.0 && m.live.grpFlash[0] == 1.0);
  m.updateRates(1.0);
  CHECK(m.live.pps > 0);
}

TEST(monitor_tap_sees_instrument_input_including_winmm_sysex) {
  Instrument inst;
  inst.prepare(48000, 256);
  Ump in = m1(0x91, 60, 100);
  in.source = 3;
  in.timeMicros = 1234;
  inst.receiveUmp(in);
  inst.receiveUmp(m2NoteOff(1, 60));  // on-screen keys: no time, gets stamped
  const uint8_t sysex[] = {0xF0, 0x7E, 0x7F, 0x06, 0x01, 0x11, 0x22, 0x33, 0xF7};
  inst.receiveSysEx(2, 0, sysex, sizeof(sysex));

  Monitor m;
  CHECK(m.drain(inst.monitorTap(), 0.0) == 4);  // two notes, two SysEx7 packets (7 bytes)
  const auto& f = m.log.filtered();
  CHECK(f.size() == 4);
  CHECK(m.log.at(f[0]).p.source == 3 && m.log.at(f[0]).p.timeMicros == 1234);
  CHECK(m.log.at(f[1]).p.timeMicros != 0);
  CHECK(m.log.at(f[2]).cat == kCatSysEx && m.log.at(f[2]).p.source == 2);
  CHECK(umpDescribe(m.log.at(f[2]).p) == "G0 SysEx7 Start n=6 : 7E 7F 06 01 11 22");
  CHECK(umpDescribe(m.log.at(f[3]).p) == "G0 SysEx7 End n=1 : 33");
  CHECK(inst.engineEventsSent() == 2);
  CHECK(inst.engineEventsDropped() == 0);
  CHECK(inst.monitorTap().dropped() == 0);
}

TEST(monitor_tap_drops_and_counts_when_full_and_never_blocks) {
  Tap tap;
  std::atomic<int> pushed{0};
  std::vector<std::thread> threads;
  for (int t = 0; t < 3; ++t)
    threads.emplace_back([&] {
      for (int i = 0; i < 4000; ++i)
        if (tap.push(m1(0x90, 60, 1))) ++pushed;
    });
  for (auto& th : threads) th.join();
  CHECK(size_t(pushed.load()) == Tap::kCapacity);
  CHECK(tap.dropped() == 12000 - Tap::kCapacity);
  Ump p;
  size_t n = 0;
  while (tap.pop(p)) ++n;
  CHECK(n == Tap::kCapacity);
}

TEST(monitor_engine_views_show_voices_cutoff_and_output) {
  Patch p;
  p.polyphony = 4;
  auto add = [&](const char* id, const char* type, std::map<std::string, float> params = {}) {
    PatchModule m;
    m.id = id;
    m.type = type;
    m.params = std::move(params);
    p.modules.push_back(std::move(m));
  };
  auto cable = [&](const char* fm, const char* fp, const char* tm, const char* tp) {
    p.cables.push_back(Cable{{fm, fp}, {tm, tp}});
    p.enableCableAmounts(p.cables.back());
  };
  add("osc", "osc.basic", {{"wave", 1.f}});
  add("vcf", "filt.svf", {{"cutoff", 1500.f}});
  add("env", "env.adsr", {{"a", 0.002f}, {"d", 0.05f}, {"s", 1.f}, {"r", 0.03f}});
  add("vca", "util.vca");
  add("vo", "io.voice", {{"level", 1.f}, {"spread", 0.f}});
  add("out", "io.out", {{"vol", 0.f}, {"clip", 0.f}});
  cable("osc", "out", "vcf", "in");
  cable("vcf", "lp", "vca", "in");
  cable("env", "env", "vca", "cv");
  cable("vca", "out", "vo", "in");
  cable("vo", "l", "out", "l");
  cable("vo", "r", "out", "r");
  p.wireAllNoteInputs();

  Engine e;
  e.prepare(48000, 256);
  e.loadPatch(p);
  e.sendUmp(m2NoteOn(4, 62, 0x8000));
  e.sendUmp(m2PolyPressure(4, 62, 0x40000000u));
  std::vector<float> l(256), r(256);
  for (int i = 0; i < 40; ++i) e.process(l.data(), r.data(), 256);

  int lane = -1;
  for (int i = 0; i < kMaxLanes; ++i)
    if (e.voiceView(i).active) lane = i;
  CHECK(lane >= 0);
  const Engine::VoiceView v = e.voiceView(lane);
  CHECK(v.gate && v.note == 62 && v.channel == 4);
  CHECK(std::fabs(v.velocity - 0.5f) < 0.01f);
  CHECK_MSG(std::fabs(v.pressure - 0.25f) < 0.02f, "pressure %g", v.pressure);
  CHECK(e.laneOwnedBy("env", lane));
  CHECK(e.laneOutput("env", 0, lane) > 0.5f);
  const float hz = e.laneCutoff("vcf", lane);
  CHECK_MSG(std::fabs(hz - 1500.f) < 1.f, "cutoff %g", hz);
  CHECK(std::isnan(e.laneCutoff("osc", lane)));

  // The scope holds the newest output, mono.
  std::vector<float> scope(256);
  CHECK(e.copyScope(scope.data(), scope.size()) == 256);
  float peak = 0;
  for (float s : scope) peak = std::max(peak, std::fabs(s));
  CHECK_MSG(peak > 0.05f, "scope peak %g", peak);
  CHECK(std::fabs(scope.back() - 0.5f * (l.back() + r.back())) < 1e-6f);

  e.sendUmp(m2NoteOff(4, 62));
  for (int i = 0; i < 400; ++i) e.process(l.data(), r.data(), 256);
  CHECK(!e.voiceView(lane).active);
}

// ------------------------------------------------------------------ CSV logs

#include <filesystem>
#include <fstream>
#include <sstream>

#include "core/midi_log.h"

namespace {

std::string readAll(const std::filesystem::path& p) {
  std::ifstream f(p, std::ios::binary);
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

std::vector<std::string> dataLines(const std::string& text) {
  std::vector<std::string> out;
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line))
    if (!line.empty() && line[0] != '#') out.push_back(line);
  return out;
}

std::filesystem::path tempLogDir() {
  auto d = std::filesystem::temp_directory_path() / "alembic-test-logs";
  std::filesystem::create_directories(d);
  return d;
}

}  // namespace

TEST(csv_log_rows_match_the_monitor_columns) {
  Ump p = m1(0xA1, 38, 119);
  p.timeMicros = 1500;
  p.source = 3;
  std::string row;
  csvlog::appendRow(row, 7, p, 1000, 42, "Launchpad Pro MIDI 2.0");
  CHECK_MSG(row == "7,500,42,Launchpad Pro MIDI 2.0,2,0,2,M1 PolyPressure,20A12677,"
                   "G0 Ch2 PolyPressure n=38 (D2) 119 (93.7%)\n",
            "%s", row.c_str());
  // Commas and quotes are quoted.
  std::string q;
  csvlog::appendRow(q, 1, umpSystem(0xF8), 0, 0, "Pad, \"blue\"");
  CHECK_MSG(q.find(",\"Pad, \"\"blue\"\"\",1,0,,System,") != std::string::npos, "%s", q.c_str());
  CHECK(csvlog::header("x", 0).find("index,time_us,delta_us,source,mt,group,channel,type,words_hex,description\n") !=
        std::string::npos);
  CHECK(csvlog::sourceLabel(kSourceUi, {}) == "On-screen keys");
  CHECK(csvlog::sourceLabel(9, [](uint16_t) { return std::string("Keys"); }) == "Keys");
  CHECK(csvlog::sourceLabel(9, {}) == "9");
}

TEST(csv_log_records_instrument_input_from_several_threads) {
  const auto file = tempLogDir() / "record.csv";
  Instrument inst;
  inst.prepare(48000, 256);
  CHECK(!inst.midiLog().recording());
  inst.receiveUmp(m1(0x90, 60, 100));  // before start: not logged
  std::string err;
  CHECK(inst.midiLog().start(file, [](uint16_t s) { return "Device " + std::to_string(s); }, 0, &err));
  CHECK(inst.midiLog().recording());
  std::vector<std::thread> threads;
  for (int t = 0; t < 3; ++t)
    threads.emplace_back([&inst, t] {
      for (int i = 0; i < 500; ++i) {
        Ump p = m1(uint8_t(0xA0 | t), 60, uint8_t(i & 0x7F));
        p.source = uint16_t(t);
        p.timeMicros = uint64_t(i + 1) * 10;
        inst.receiveUmp(p);
      }
    });
  for (auto& th : threads) th.join();
  const uint8_t sysex[] = {0xF0, 0x7E, 0x7F, 0x06, 0x01, 0xF7};
  inst.receiveSysEx(4, 0, sysex, sizeof(sysex));
  inst.midiLog().stop();
  CHECK(!inst.midiLog().recording());
  inst.receiveUmp(m1(0x90, 61, 100));  // after stop: not logged

  const std::string text = readAll(file);
  const auto lines = dataLines(text);
  CHECK_MSG(lines.size() == 1 + 1500 + 1, "lines %zu", lines.size());  // header + notes + one SysEx7
  CHECK(lines.size() > 2 && lines[1].rfind("1,", 0) == 0);
  CHECK(text.find("Device 2,2,0,3,M1 PolyPressure") != std::string::npos);
  CHECK(text.find(",SysEx7,") != std::string::npos);
  CHECK(text.find("# end packets=1501 dropped=0") != std::string::npos);
  CHECK(inst.midiLog().count() == 1501);

  // A second take starts a fresh file.
  const auto file2 = tempLogDir() / "record2.csv";
  CHECK(inst.midiLog().start(file2, {}, 0, &err));
  inst.receiveUmp(m1(0x90, 62, 100));
  inst.midiLog().stop();
  CHECK(dataLines(readAll(file2)).size() == 2);
  std::filesystem::remove(file);
  std::filesystem::remove(file2);
}

TEST(csv_log_export_writes_rows_and_reports_bad_paths) {
  const auto file = tempLogDir() / "export.csv";
  std::vector<csvlog::Row> rows;
  for (int i = 0; i < 3; ++i) {
    Ump p = m2NoteOn(0, uint8_t(60 + i), 0xC000);
    p.timeMicros = 2000 + uint64_t(i) * 100;
    rows.push_back({p, i ? 100 : 0});
  }
  std::string err;
  CHECK(csvlog::writeFile(file, rows, {}, 1000, "Monitor export", &err));
  const std::string text = readAll(file);
  const auto lines = dataLines(text);
  CHECK(lines.size() == 4);
  CHECK(lines.size() == 4 && lines[3].rfind("3,1200,100,On-screen keys,4,0,1,M2 NoteOn,40903E00 C0000000,", 0) == 0);
  CHECK(text.find("# end packets=3") != std::string::npos);
  std::filesystem::remove(file);

  // A folder can't be opened as a file.
  CHECK(!csvlog::writeFile(tempLogDir(), rows, {}, 0, "x", &err));
  CHECK(!err.empty());
}
