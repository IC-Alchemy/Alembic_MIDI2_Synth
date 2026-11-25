// Interop: Alembic's MIDI-CI Initiator drives the Launchpad Pro MIDI 2.0
// firmware's own responder and Property Exchange code, compiled for the host
// (see launchpad_shim.cpp). Built only when a launchpad-pro-MIDI2 checkout is
// given to CMake (ALEMBIC_LAUNCHPAD_DIR); see tests/README.md.
//
// Every message crosses as SysEx7 UMP into Alembic (packetized and
// reassembled, as from Windows MIDI Services) and as whole payloads into the
// firmware (as its midici.c hands them over).

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "ci/sysex7.h"
#include "host/instrument.h"
#include "launchpad_shim.h"

namespace {
int failures = 0;
#define EXPECT(c)                                              \
  do {                                                         \
    if (!(c)) {                                                \
      ++failures;                                              \
      std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); \
    }                                                          \
  } while (0)

struct settings lp;  // the firmware's live settings
int applied = 0;
const struct settings* lpGet() { return &lp; }
void lpApply(const struct settings* s) {
  lp = *s;
  ++applied;
}

constexpr uint16_t kLaunchpadSource = 3;
}  // namespace

int main() {
  settings_defaults(&lp);
  midici_responder_init();
  midici_pe_bind(lpGet, lpApply);

  alembic::Instrument inst;
  inst.prepare(48000, 256);
  std::vector<std::vector<uint8_t>> toLaunchpad;
  inst.setCiSend([&](uint16_t source, uint8_t, const uint8_t* p, size_t n) {
    if (source == kLaunchpadSource) toLaunchpad.emplace_back(p, p + n);
  });

  // Runs both sides until nothing moves.
  auto pump = [&] {
    for (int round = 0; round < 200; ++round) {
      bool moved = false;
      std::vector<std::vector<uint8_t>> in;
      in.swap(toLaunchpad);
      for (const auto& m : in) {
        moved = true;
        lpshim::handler(0, m.data(), uint16_t(m.size()));
      }
      midici_responder_poll();
      while (!lpshim::outbox.empty()) {
        moved = true;
        const auto m = std::move(lpshim::outbox.front());
        lpshim::outbox.pop_front();
        for (auto u : alembic::ci::packetizeSysEx7(0, m.data(), m.size(), 0)) {
          u.source = kLaunchpadSource;
          inst.receiveUmp(u);
        }
      }
      inst.tick();
      if (!moved && toLaunchpad.empty()) return;
    }
  };

  auto& devs = inst.devices();
  devs.discover(kLaunchpadSource, 0);
  pump();

  const alembic::RemoteView* v = devs.firstLaunchpad();
  EXPECT(v != nullptr);
  if (!v) {
    std::printf("no Launchpad found\n");
    for (const auto& e : inst.ciLog()) std::printf("  %s %s\n", e.outgoing ? ">" : "<", e.text.c_str());
    return 1;
  }
  EXPECT(v->launchpad);
  EXPECT(v->ready);
  EXPECT(v->status.empty());
  EXPECT(v->scaleNames.size() == 25);
  EXPECT(v->scale["root"].asInt(-1) == lp.root);
  EXPECT(v->scale["layout"].isString());
  EXPECT(v->play["channel"].asInt(-1) == lp.channel + 1);
  EXPECT(v->enumOf("X-PlayOptions", "pressureMode").size() >= 3);
  int lo = -1, hi = -1;
  EXPECT(v->rangeOf("X-ScaleSettings", "scale", &lo, &hi) && lo == 0 && hi == 24);
  EXPECT(lp_pe::subscriptions() == 0x18);  // X-ScaleSettings and X-PlayOptions
  const uint32_t muid = v->muid;

  // A change from Alembic reaches the firmware.
  EXPECT(devs.change(muid, "X-ScaleSettings", "root", alembic::Json(5)));
  pump();
  EXPECT(lp.root == 5);
  EXPECT(devs.view(muid)->status.empty());

  EXPECT(devs.change(muid, "X-PlayOptions", "velocityCurve", alembic::Json(std::string("hard"))));
  pump();
  EXPECT(lp.velocity_curve == CURVE_HARD);
  EXPECT(lp.root == 5);  // the other resource is untouched

  // A change on the device (its Setup menu) comes back through the subscription.
  lp.scale = 7;
  lp.pressure_mode = PRESS_CHANNEL;
  pump();
  v = devs.view(muid);
  EXPECT(v->scale["scale"].asInt(-1) == 7);
  EXPECT(v->play["pressureMode"].asString("") == "channel");

  // Firmware with instant aftertouch offers a fourth pressure threshold.
  const auto thresholds = devs.view(muid)->enumOf("X-PlayOptions", "pressureThreshold");
  if (std::find(thresholds.begin(), thresholds.end(), "instant") != thresholds.end()) {
    std::printf("firmware offers instant aftertouch\n");
    EXPECT(devs.change(muid, "X-PlayOptions", "pressureThreshold", alembic::Json(std::string("instant"))));
    pump();
    EXPECT(lp.pressure_threshold == 3);
    EXPECT(devs.view(muid)->status.empty());
  }

  // A value the firmware refuses: the screen goes back to the device's value.
  const int before = applied;
  EXPECT(devs.change(muid, "X-PlayOptions", "channel", alembic::Json(17)));
  pump();
  v = devs.view(muid);
  EXPECT(applied == before);
  EXPECT(v->play["channel"].asInt(-1) == lp.channel + 1);
  EXPECT(!v->status.empty());

  if (failures || std::getenv("ALEMBIC_SHOW_LOG")) {
    for (const auto& e : inst.ciLog()) std::printf("  %s %s\n", e.outgoing ? ">" : "<", e.text.c_str());
  }
  std::printf("launchpad interop: %d failure(s)\n", failures);
  return failures ? 1 : 0;
}
