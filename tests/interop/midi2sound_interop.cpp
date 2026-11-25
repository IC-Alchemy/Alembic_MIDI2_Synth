// Interop: MIDI2Sound's MIDI-CI agent (a separate implementation, written
// for an earlier app) discovers Alembic and queries it, over UMP SysEx7 in
// memory. Built only when a MIDI2Sound checkout is given to CMake
// (ALEMBIC_MIDI2SOUND_DIR) or to the compiler by hand; see tests/README.md.

#include <cstdio>
#include <vector>

#include "ci/ci_agent.h"
#include "ci/sysex7.h"
#include "host/instrument.h"

namespace {
int failures = 0;
#define EXPECT(c)                                                     \
  do {                                                                \
    if (!(c)) {                                                       \
      ++failures;                                                     \
      std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c);        \
    }                                                                 \
  } while (0)
}  // namespace

int main() {
  alembic::Instrument inst;
  inst.prepare(48000, 256);

  std::vector<m2s::UmpPacket> toAgent;
  std::vector<alembic::Ump> toAlembic;

  // Alembic -> agent: payloads packetized as SysEx7 on endpoint 0.
  inst.setCiSend([&](uint16_t, uint8_t group, const uint8_t* p, size_t n) {
    for (const auto& u : alembic::ci::packetizeSysEx7(group, p, n, 0)) {
      m2s::UmpPacket q;
      q.words[0] = u.w[0];
      q.words[1] = u.w[1];
      q.wordCount = 2;
      q.source = 0;
      toAgent.push_back(q);
    }
  });

  m2s::ci::CiAgent agent(
      m2s::ci::CiIdentity{},
      [&](uint16_t, const uint32_t* w, size_t count) {
        for (size_t i = 0; i + 1 < count; i += 2) {
          alembic::Ump u;
          u.w[0] = w[i];
          u.w[1] = w[i + 1];
          u.words = 2;
          u.source = 7;
          toAlembic.push_back(u);
        }
        return true;
      },
      [](const m2s::UmpPacket&) {}, [] { return std::vector<uint16_t>{0}; });

  std::wstring err;
  EXPECT(agent.discover(&err));
  for (int round = 0; round < 40; ++round) {
    agent.pump();
    for (const auto& u : toAlembic) inst.receiveUmp(u);
    toAlembic.clear();
    inst.tick();
    for (const auto& p : toAgent) agent.receive(p);
    toAgent.clear();
  }
  agent.pump();

  const auto snap = agent.snapshot();
  const m2s::CiPeer* peer = nullptr;
  for (const auto& p : snap.peers)
    if (p.muid == inst.ci().muid()) peer = &p;
  EXPECT(peer != nullptr);
  if (peer) {
    std::printf("MIDI2Sound sees MUID %07X: v%d, categories 0x%02X, max SysEx %u, \"%s\"\n", peer->muid, peer->version,
                peer->categories, peer->maxSysEx, peer->productInstanceId.c_str());
    std::printf("  profiles %zu on / %zu off, PE caps %d (simultaneous %d)\n", peer->profilesEnabled.size(),
                peer->profilesDisabled.size(), peer->hasPeCaps, peer->peSimultaneous);
    std::printf("  ResourceList status %d: %.120s...\n", peer->resourceListStatus, peer->resourceList.c_str());
    std::printf("  DeviceInfo status %d: %s\n", peer->deviceInfoStatus, peer->deviceInfo.c_str());
    for (const auto& n : peer->notes) std::printf("  note: %s\n", n.c_str());
    EXPECT(peer->answeredDiscovery);
    EXPECT(peer->categories == 0x0C);
    EXPECT(peer->maxSysEx == 4096);
    EXPECT(peer->hasEndpointInfo && peer->productInstanceId == "Alembic");
    EXPECT(peer->hasProfiles && peer->profilesEnabled.size() == 2 && peer->profilesDisabled.size() == 1);
    EXPECT(peer->hasPeCaps && peer->peSimultaneous == 4);
    EXPECT(peer->resourceListStatus == 200 && peer->resourceList.find("X-Patch") != std::string::npos);
    EXPECT(peer->deviceInfoStatus == 200 && peer->deviceInfo.find("\"family\":\"Alembic\"") != std::string::npos);
    EXPECT(!peer->hasProcessInquiry);
  }
  std::printf("%s (%d failures)\n", failures ? "FAILED" : "interop ok", failures);
  return failures ? 1 : 0;
}
