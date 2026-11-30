// The three threads of the app at once: an audio thread rendering, a MIDI
// thread sending notes and MIDI-CI, and a control thread switching presets,
// moving parameters and reading meters. Meant to run under ThreadSanitizer
// (see tests/README.md); in a plain build it checks nothing breaks.

#include <atomic>
#include <chrono>
#include <cmath>
#include <thread>
#include <vector>

#include "ci/ms_midici.h"
#include "ci/sysex7.h"
#include "host/instrument.h"
#include "test_main.h"

using namespace alembic;

TEST(threads_audio_midi_and_control_together) {
  Instrument inst;
  inst.prepare(48000, 256);
  std::atomic<size_t> ciBytesOut{0};
  inst.setCiSend([&](uint16_t, uint8_t, const uint8_t*, size_t n) { ciBytesOut += n; });

  std::atomic<bool> stop{false};
  std::atomic<bool> finite{true};
  std::atomic<long> blocks{0};

  std::thread audio([&] {
    std::vector<float> l(256), r(256);
    while (!stop.load()) {
      inst.engine().process(l.data(), r.data(), 256);
      for (int i = 0; i < 256; ++i)
        if (!std::isfinite(l[size_t(i)]) || !std::isfinite(r[size_t(i)])) finite = false;
      ++blocks;
    }
  });

  std::thread midi([&] {
    // A Discovery inquiry (broadcast), as SysEx7 UMP from endpoint 3.
    ci::ms::DiscoveryReplyFields f{};
    f.SourceMuid = 0x0123456;
    f.DestinationMuid = ci::ms::MuidBroadcast;
    f.ManufacturerSysExId[0] = 0x7D;
    f.CapabilityCategories = ci::ms::CategoryPropertyExchange;
    f.ReceivableMaximumSysExSize = 4096;
    f.MessageVersion = 0x02;
    uint8_t discovery[64];
    const size_t discoveryLen = ci::ms::BuildDiscovery(f, discovery, sizeof discovery);
    for (int round = 0; !stop.load() && round < 4000; ++round) {
      const uint8_t note = uint8_t(36 + (round * 7) % 48);
      inst.receiveUmp(m2NoteOn(0, note, 40000));
      inst.receiveUmp(m2NoteOff(0, uint8_t(36 + (round * 7 + 29) % 48)));
      if (round % 50 == 0)
        for (const auto& u : ci::packetizeSysEx7(0, discovery, discoveryLen, 3)) inst.receiveUmp(u);
      if (round % 300 == 0) inst.receiveUmp(m2ProgramChange(0, uint8_t((round / 300) % 12)));
      std::this_thread::yield();
    }
  });

  // Control thread: this one.
  const auto start = std::chrono::steady_clock::now();
  int i = 0;
  while (std::chrono::steady_clock::now() - start < std::chrono::milliseconds(1500)) {
    inst.tick();
    if (i % 40 == 0) inst.loadProgram((i / 40) % inst.presets().size());
    // A copy: a Note In change commits and rebuilds the engine's module list.
    const auto modules = inst.engine().patch().modules;
    for (const auto& m : modules) {
      const ModuleDef* d = findModule(m.type);
      if (!d) continue;
      for (int r = 0; r < d->readouts; ++r) (void)inst.engine().readout(m.id, r);
      if (!d->params.empty()) {
        const auto& spec = d->params[size_t(i) % d->params.size()];
        inst.setParam(m.id, spec.key, spec.fromNorm(float(i % 17) / 16.f));
      }
    }
    inst.setMacro(i % kMacroCount, float(i % 11) / 10.f);
    (void)inst.ciLog();
    ++i;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  stop = true;
  midi.join();
  audio.join();
  inst.tick();

  CHECK(finite.load());
  CHECK(blocks.load() > 50);
  CHECK(ciBytesOut.load() > 0);
  std::printf("     %ld audio blocks, %d control rounds, %zu CI bytes sent\n", blocks.load(), i, ciBytesOut.load());
}
