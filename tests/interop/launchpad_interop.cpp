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

#ifdef LP_HAS_TUNING
extern "C" {
#include "scales/scales.h"
#include "scales/tuning.h"
}
#include <cmath>
#endif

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
#ifdef LP_HAS_TUNING
  const size_t kScales = 61;
  const int kTopScale = 60;
#else
  const size_t kScales = 25;
  const int kTopScale = 24;
#endif
  EXPECT(v->scaleNames.size() == kScales);
  EXPECT(v->scale["root"].asInt(-1) == lp.root);
  EXPECT(v->scale["layout"].isString());
  EXPECT(v->play["channel"].asInt(-1) == lp.channel + 1);
  EXPECT(v->enumOf("X-PlayOptions", "pressureMode").size() >= 3);
  int lo = -1, hi = -1;
  EXPECT(v->rangeOf("X-ScaleSettings", "scale", &lo, &hi) && lo == 0 && hi == kTopScale);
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

#ifdef LP_HAS_TUNING
  namespace ito = alembic::intonation;
  // The two implementations agree: the firmware's integer maths against
  // Alembic's (Pico2Seq's floats), for every tuning, tonic and note.
  {
    int worst = 0, tonicMismatch = 0, setMismatch = 0;
    EXPECT(ito::tuningCount() == TUNING_COUNT);
    for (int i = 0; i < TUNING_COUNT && i < ito::tuningCount(); ++i) {
      const struct tuning_def& t = TUNINGS[i];
      const ito::TuningInfo info = ito::tuningAt(i);
      EXPECT(info.id == t.id && info.name == t.name && info.degrees == t.degrees);
      EXPECT(ito::defaultScale(t.id) == t.default_scale);
      for (int sc = 0; sc < SCALE_COUNT; ++sc)
        if (ito::offers(t.id, sc) != (tuning_offers(&t, uint8_t(sc)) != 0)) ++setMismatch;
      for (int a4 : {4150, 4400, 4423, 4660})
        for (int tonic = 0; tonic < 12; ++tonic) {
          ito::Setting st{t.id, tonic, a4, ito::defaultScale(t.id)};
          if (ito::tonicNote(st) != tuning_tonic_note(&t, uint8_t(tonic))) ++tonicMismatch;
          for (int note = 0; note < 128; ++note) {
            const long mine = std::lround(std::clamp(ito::noteSemitones(st, note) * 512.0, 0.0, 65535.0));
            const int theirs = tuning_pitch79(t.id, uint8_t(tonic), uint16_t(a4), uint8_t(note));
            worst = std::max(worst, int(std::labs(mine - theirs)));
          }
        }
    }
    std::printf("tunings agree: worst pitch difference %d / 512 semitone\n", worst);
    EXPECT(worst <= 1);
    EXPECT(tonicMismatch == 0);
    EXPECT(setMismatch == 0);
    for (int i = 0; i < SCALE_COUNT; ++i) {
      const ito::ScaleDef& mine = ito::scale(i);
      bool same = std::string(mine.name) == SCALES[i].name && mine.count == SCALES[i].n && mine.degrees == SCALES[i].degrees;
      for (int k = 0; k < mine.count && same; ++k) same = mine.steps[size_t(k)] == SCALES[i].steps[k];
      EXPECT(same);
    }
  }

  // Intonation, linked: Alembic took the Launchpad's setting when it appeared.
  EXPECT(inst.linkState() == alembic::Instrument::Link::Linked);
  EXPECT(inst.intonation().tuningId == lp.tuning && inst.intonation().tonic == lp.root &&
         inst.intonation().scale == lp.scale && inst.intonation().a4Tenths == lp.a4_tenths);
  EXPECT(devs.view(muid)->tuningList.size() == size_t(TUNING_COUNT));

  // Alembic -> Launchpad: a tuning with a scale only it offers, in one Set.
  inst.setIntonation(ito::Setting{1, 2, 4420, 33});  // 24-EDO, tonic D, 442.0 Hz, Maqam Bayati
  pump();
  EXPECT(lp.tuning == 1 && lp.root == 2 && lp.a4_tenths == 4420);
  EXPECT(std::string(SCALES[lp.scale].name) == ito::scale(33).name);  // scales match by name
  EXPECT(devs.view(muid)->status.empty());
  EXPECT(inst.intonation().scale == 33);
  // In 24-EDO the tonic D is degree 4 above 60, so note 64 plays D and 65 a quarter tone above.
  EXPECT(ito::tonicNote(inst.intonation()) == 64);
  EXPECT(std::fabs(inst.engine().noteTable()[64] - 62.f - 12.f * std::log2(442.f / 440.f)) < 1e-3f);
  EXPECT(std::fabs(inst.engine().noteTable()[65] - inst.engine().noteTable()[64] - 0.5f) < 1e-3f);

  // Launchpad -> Alembic: its Tuning page picks Just Intonation.
  lp.tuning = 32;
  lp.scale = settings_scale_for(32, lp.scale);
  pump();
  EXPECT(inst.intonation().tuningId == 32 && inst.intonation().scale == lp.scale);
  EXPECT(std::fabs(inst.engine().noteTable()[66] - (62.f + 3.8631f + 12.f * std::log2(442.f / 440.f))) < 2e-3f);

  // Unlinked: changes stay on each side.
  inst.setIntonationLink(false);
  inst.setIntonation(ito::Setting{0, 0, 4400, 0});
  pump();
  EXPECT(lp.tuning == 32);
  EXPECT(inst.linkState() == alembic::Instrument::Link::Off);
  // Linking again sends Alembic's setting.
  inst.setIntonationLink(true);
  pump();
  EXPECT(lp.tuning == 0 && lp.root == 0 && lp.a4_tenths == 4400 && lp.scale == 0);
  EXPECT(inst.linkState() == alembic::Instrument::Link::Linked);
#endif

  // A dual preset sets up the split, each half's play options and its key as it loads.
  {
    const int dual = inst.presets().find("Northern Arc");
    const int lead = inst.presets().find("Copper Ladder");
    EXPECT(dual >= 0 && lead >= 0);
    const alembic::Patch& dualPatch = inst.presets().at(dual).patch;
    EXPECT(dualPatch.keyScale >= 0);
    lp.split_mode = SPLIT_OFF;
    lp.channel = 4;
    lp.pressure_threshold = THRESH_HIGH;
    lp.root = uint8_t((dualPatch.keyTonic + 5) % 12);
    const uint64_t pushes = inst.launchpadPushes();
    inst.loadProgram(dual);
    pump();
    EXPECT(inst.launchpadPushes() == pushes + 1);
    EXPECT(devs.view(muid)->status.empty());
    EXPECT(lp.root == dualPatch.keyTonic);
#ifdef LP_HAS_TUNING
    EXPECT(std::string(SCALES[lp.scale].name) == alembic::intonation::scale(dualPatch.keyScale).name);
#endif
    EXPECT(inst.intonation().tonic == dualPatch.keyTonic && inst.intonation().scale == dualPatch.keyScale);
#ifdef LP_HAS_SIDES
    EXPECT(lp.split_mode == SPLIT_X && lp.channel == 0 && lp.upper_channel == 1);
    EXPECT(lp.velocity_mode == VEL_PEAK_WINDOW && lp.velocity_curve == CURVE_LINEAR);
    EXPECT(lp.pressure_mode == PRESS_POLY && lp.pressure_threshold == THRESH_INSTANT);
    EXPECT(lp.pressure_smoothing == SMOOTH_HEAVY && lp.pressure_response == PRESP_HEAVY);
    EXPECT(lp.upper_velocity_mode == VEL_TWO_STAGE && lp.upper_velocity_curve == CURVE_HARD);
    EXPECT(lp.upper_pressure_mode == PRESS_POLY && lp.upper_pressure_threshold == THRESH_MED);
    EXPECT(lp.upper_pressure_smoothing == SMOOTH_HEAVY && lp.upper_pressure_response == PRESP_HEAVY);
#endif
    // A single-part preset turns the split off and plays two-stage, hard, heavy.
    const alembic::Patch& leadPatch = inst.presets().at(lead).patch;
    inst.loadProgram(lead);
    pump();
    EXPECT(devs.view(muid)->status.empty());
    EXPECT(lp.root == leadPatch.keyTonic);
#ifdef LP_HAS_TUNING
    EXPECT(std::string(SCALES[lp.scale].name) == alembic::intonation::scale(leadPatch.keyScale).name);
    // A key in a scale the Launchpad doesn't have (Lydian Dominant, in firmware
    // without it): the root still goes, the Launchpad keeps its scale, and
    // Alembic keeps playing the preset's.
    {
      int lydian = -1;
      for (int i = 0; i < inst.presets().size() && lydian < 0; ++i)
        if (inst.presets().at(i).patch.keyScale == 26) lydian = i;
      EXPECT(lydian >= 0);
      const alembic::Patch& lyd = inst.presets().at(lydian).patch;
      bool deviceHasIt = false;
      for (int i = 0; i < SCALE_COUNT; ++i) deviceHasIt = deviceHasIt || std::string(SCALES[i].name) == "Lydian Dominant";
      const int scaleBefore = lp.scale;
      inst.loadProgram(lydian);
      pump();
      pump();
      EXPECT(lp.root == lyd.keyTonic);
      EXPECT(inst.intonation().scale == 26 && inst.intonation().tonic == lyd.keyTonic);
      if (deviceHasIt) EXPECT(std::string(SCALES[lp.scale].name) == "Lydian Dominant");
      else EXPECT(lp.scale == scaleBefore);
      EXPECT(devs.view(muid)->status.empty());
      inst.loadProgram(lead);
      pump();
    }
#endif
    EXPECT(lp.split_mode == SPLIT_OFF && lp.channel == 0);
    EXPECT(lp.velocity_mode == VEL_TWO_STAGE && lp.velocity_curve == CURVE_HARD);
    EXPECT(lp.pressure_smoothing == SMOOTH_HEAVY && lp.pressure_response == PRESP_HEAVY);
    // Unlinked, a preset leaves the device alone.
    inst.setIntonationLink(false);
    pump();
    lp.pressure_threshold = THRESH_LOW;
    inst.loadProgram(dual);
    pump();
    EXPECT(lp.pressure_threshold == THRESH_LOW);
    // Linking again sends the loaded preset's settings and key.
    lp.root = uint8_t((dualPatch.keyTonic + 5) % 12);
    inst.setIntonationLink(true);
    pump();
#ifdef LP_HAS_SIDES
    EXPECT(lp.pressure_threshold == THRESH_INSTANT);
#endif
    EXPECT(lp.root == dualPatch.keyTonic);
    EXPECT(devs.view(muid)->status.empty());
  }

  if (failures || std::getenv("ALEMBIC_SHOW_LOG")) {
    for (const auto& e : inst.ciLog()) std::printf("  %s %s\n", e.outgoing ? ">" : "<", e.text.c_str());
  }
  std::printf("launchpad interop: %d failure(s)\n", failures);
  return failures ? 1 : 0;
}
