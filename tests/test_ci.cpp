// MIDI-CI responder tests. The "initiator" side here is built only from
// Microsoft's vendored builders, and every reply is checked with Microsoft's
// parser, so the responder is held to an implementation it did not write.

#include <algorithm>
#include <chrono>
#include <thread>
#include <cmath>
#include <string>
#include <vector>

#include "ci/ms_midici.h"
#include "ci/sysex7.h"
#include "host/instrument.h"
#include "test_main.h"
#include "win/midi_io.h"

using namespace alembic;
namespace ms = ::WindowsMidiServicesCapabilityInquiry;

namespace {

constexpr uint32_t kMe = 0x0123456;  // the initiator's MUID
constexpr uint32_t kSynthMuid = 0x0654321;

struct Sent {
  uint16_t source;
  uint8_t group;
  std::vector<uint8_t> payload;
  ms::ParsedMessage msg;
};

struct Rig {
  Instrument inst{ci::Identity{}, kSynthMuid};
  std::vector<Sent> out;
  uint32_t maxSysEx = 4096;
  uint8_t nextRequest = 1;

  Rig() {
    // These tests were written around the original first preset, a single
    // part with "flt" and "env" modules; it is archived now, so show it.
    inst.setShowArchivedPresets(true);
    inst.prepare(48000, 256);
    inst.loadProgram(inst.presets().find("First Light"));
    inst.setCiSend([this](uint16_t s, uint8_t g, const uint8_t* p, size_t n) {
      Sent x{s, g, std::vector<uint8_t>(p, p + n), {}};
      if (ms::Parse(x.payload.data(), x.payload.size(), x.msg) != ms::ParseStatus::Ok) x.msg.Type = ms::MessageType::Unknown;
      out.push_back(std::move(x));
    });
  }
  void deliver(const std::vector<uint8_t>& payload, uint16_t source = 2, uint8_t group = 0) {
    inst.receiveSysEx(source, group, payload.data(), payload.size());
    inst.tick();
  }
  void deliver(const uint8_t* p, size_t n) { deliver(std::vector<uint8_t>(p, p + n)); }
  void runAudio(int blocks = 4) {
    std::vector<float> l(256), r(256);
    for (int i = 0; i < blocks; ++i) inst.engine().process(l.data(), r.data(), 256);
  }

  void discover(uint32_t max = 4096, uint8_t version = 0x02) {
    maxSysEx = max;
    ms::DiscoveryReplyFields f{};
    f.SourceMuid = kMe;
    f.DestinationMuid = ms::MuidBroadcast;
    f.ManufacturerSysExId[0] = 0x7D;
    f.CapabilityCategories = ms::CategoryProfileConfiguration | ms::CategoryPropertyExchange;
    f.ReceivableMaximumSysExSize = max;
    f.OutputPathId = 3;
    f.MessageVersion = version;
    uint8_t buf[64];
    deliver(buf, ms::BuildDiscovery(f, buf, sizeof buf));
  }

  // Sends a PE inquiry (chunked against `chunkData` bytes per chunk) and
  // returns the reassembled reply header and body.
  struct PeResult {
    Json header;
    std::string body;
    int chunks = 0;
    bool ok = false;
  };
  PeResult pe(ms::MessageType type, const std::string& header, const std::string& body = "", size_t chunkData = 2000) {
    const uint8_t rid = nextRequest++;
    const size_t chunkCount = body.empty() ? 1 : (body.size() + chunkData - 1) / chunkData;
    out.clear();
    for (size_t c = 0; c < chunkCount; ++c) {
      ms::PropertyExchangeMessageFields f{};
      f.Type = type;
      f.SourceMuid = kMe;
      f.DestinationMuid = inst.ci().muid();
      f.RequestId = rid;
      f.Header = c == 0 ? reinterpret_cast<const uint8_t*>(header.data()) : nullptr;
      f.HeaderByteCount = c == 0 ? uint16_t(header.size()) : 0;
      f.ChunkCount = uint16_t(chunkCount);
      f.ChunkNumber = uint16_t(c + 1);
      const size_t off = c * chunkData;
      const size_t n = body.empty() ? 0 : std::min(chunkData, body.size() - off);
      f.Data = n ? reinterpret_cast<const uint8_t*>(body.data() + off) : nullptr;
      f.DataByteCount = uint16_t(n);
      std::vector<uint8_t> buf(ms::PropertyExchangeFixedByteCount + header.size() + n + 8);
      buf.resize(ms::BuildPropertyExchangeMessage(f, buf.data(), buf.size()));
      inst.receiveSysEx(2, 0, buf.data(), buf.size());
    }
    inst.tick();
    return collect(uint8_t(static_cast<uint8_t>(type) + 1), rid);
  }
  PeResult collect(uint8_t replyType, int rid) {
    PeResult r;
    std::string headerText;
    int expected = -1;
    for (const auto& s : out) {
      if (static_cast<uint8_t>(s.msg.Type) != replyType || !s.msg.HasPropertyExchangeFields) continue;
      const auto& p = s.msg.PropertyExchange;
      if (rid >= 0 && p.RequestId != rid) continue;
      CHECK_MSG(s.payload.size() <= maxSysEx, "chunk of %zu bytes exceeds the declared %u", s.payload.size(), maxSysEx);
      CHECK(s.msg.DestinationMuid == kMe);
      CHECK(p.ChunkNumber == r.chunks + 1);
      if (p.ChunkNumber == 1) headerText.assign(s.payload.begin() + p.HeaderOffset, s.payload.begin() + p.HeaderOffset + p.HeaderByteCount);
      else CHECK(p.HeaderByteCount == 0);
      r.body.append(s.payload.begin() + p.DataOffset, s.payload.begin() + p.DataOffset + p.DataByteCount);
      expected = p.ChunkCount;
      ++r.chunks;
    }
    std::string err;
    r.header = Json::parse(headerText, &err);
    r.ok = err.empty() && r.chunks > 0 && r.chunks == expected;
    return r;
  }
  std::vector<Sent> ofType(ms::MessageType t) const {
    std::vector<Sent> v;
    for (const auto& s : out)
      if (s.msg.Type == t) v.push_back(s);
    return v;
  }
};

}  // namespace

TEST(ci_all_inputs_skips_discovery_on_loopbacks) {
  alembic::win::MidiEndpoint hardware;
  hardware.id = L"pico";
  hardware.canSend = true;
  alembic::win::MidiEndpoint loopback;
  loopback.id = L"loop";
  loopback.canSend = true;
  loopback.loopback = true;
  CHECK(hardware.canDiscover(L""));
  CHECK(!loopback.canDiscover(L""));
  CHECK(loopback.canDiscover(loopback.id));
  CHECK(!hardware.canDiscover(loopback.id));
  hardware.canSend = false;
  CHECK(!hardware.canDiscover(L""));
}

TEST(ci_discovery_reply) {
  Rig rig;
  rig.discover(1024);
  const auto r = rig.ofType(ms::MessageType::DiscoveryReply);
  CHECK(r.size() == 1);
  if (r.empty()) return;
  const auto& m = r[0].msg;
  CHECK(m.SourceMuid == kSynthMuid);
  CHECK(m.DestinationMuid == kMe);
  CHECK(m.VersionFormat == 0x02);
  CHECK(r[0].payload[29] == 3);  // output path id echoed
  CHECK(r[0].source == 2);
  const auto& p = r[0].payload;
  CHECK(p.size() == ms::DiscoveryReplyByteCount);
  CHECK(p[13] == 0x7D && p[14] == 0 && p[15] == 0);
  CHECK(p[24] == (ms::CategoryProfileConfiguration | ms::CategoryPropertyExchange));
  CHECK(ms::ReadTwentyEightBitValue(p.data() + 25) == 4096);
  CHECK(p[30] == 0x7F);  // function block

  // The responder keeps format 2 for its MUID, including for format 1 peers.
  rig.out.clear();
  rig.discover(1024, 0x01);
  const auto r1 = rig.ofType(ms::MessageType::DiscoveryReply);
  CHECK(r1.size() == 1 && r1[0].msg.VersionFormat == 0x02 && r1[0].payload.size() == ms::DiscoveryReplyByteCount);
}

TEST(ci_ignores_other_devices_and_naks_the_unknown) {
  Rig rig;
  rig.discover();
  rig.out.clear();
  uint8_t buf[64];
  // Endpoint inquiry for someone else: silence.
  rig.deliver(buf, ms::BuildEndpointInquiry(kMe, 0x0777777, 0, buf, sizeof buf));
  CHECK(rig.out.empty());
  // Process Inquiry is not implemented: NAK with the original sub-ID.
  rig.deliver(buf, ms::BuildProcessInquiryCapabilities(kMe, rig.inst.ci().muid(), buf, sizeof buf));
  const auto naks = rig.ofType(ms::MessageType::Nak);
  CHECK(naks.size() == 1);
  if (!naks.empty()) {
    CHECK(naks[0].msg.HasAcknowledgmentFields);
    CHECK(naks[0].msg.Acknowledgment.OriginalMessageType == 0x40);
    CHECK(naks[0].msg.Acknowledgment.StatusCode == ms::NakStatusMessageNotSupported);
  }
  // Garbage is ignored, not answered.
  rig.out.clear();
  const uint8_t junk[] = {0x7E, 0x7F, 0x0D};
  rig.deliver(junk, sizeof junk);
  CHECK(rig.out.empty());
}

TEST(ci_endpoint_and_invalidate_muid) {
  Rig rig;
  rig.discover();
  rig.out.clear();
  uint8_t buf[64];
  rig.deliver(buf, ms::BuildEndpointInquiry(kMe, kSynthMuid, ms::EndpointStatusProductInstanceId, buf, sizeof buf));
  const auto r = rig.ofType(ms::MessageType::EndpointReply);
  CHECK(r.size() == 1);
  if (!r.empty()) {
    const auto& e = r[0].msg.Endpoint;
    const std::string pid(r[0].payload.begin() + e.InformationOffset, r[0].payload.begin() + e.InformationOffset + e.InformationByteCount);
    CHECK(pid == "Alembic");
  }
  // Someone invalidates our MUID: we take a new one.
  rig.deliver(buf, ms::BuildInvalidateMuid(kMe, kSynthMuid, buf, sizeof buf));
  CHECK(rig.inst.ci().muid() != kSynthMuid);
  CHECK(ms::MuidIsUsable(rig.inst.ci().muid()));
}

TEST(ci_profiles_inquiry_and_switching) {
  Rig rig;
  rig.discover();
  rig.out.clear();
  uint8_t buf[128];
  ms::ProfileMessageFields q{};
  q.Type = ms::MessageType::ProfileInquiry;
  q.SourceMuid = kMe;
  q.DestinationMuid = kSynthMuid;
  rig.deliver(buf, ms::BuildProfileMessage(q, buf, sizeof buf));
  auto r = rig.ofType(ms::MessageType::ProfileInquiryReply);
  CHECK(r.size() == 1);
  if (!r.empty()) {
    CHECK(r[0].msg.Profile.EnabledProfileCount == 2);   // macro knobs, clock
    CHECK(r[0].msg.Profile.DisabledProfileCount == 1);  // MPE
    const uint8_t* dis = r[0].payload.data() + r[0].msg.Profile.DisabledProfileOffset;
    const uint8_t mpe[5] = {0x7D, 0x00, 0x00, 0x41, 0x01};
    CHECK(std::equal(mpe, mpe + 5, dis));
  }
  // Channel-addressed inquiry: none there.
  rig.out.clear();
  q.DeviceId = 0x00;
  rig.deliver(buf, ms::BuildProfileMessage(q, buf, sizeof buf));
  r = rig.ofType(ms::MessageType::ProfileInquiryReply);
  CHECK(r.size() == 1 && r[0].msg.Profile.EnabledProfileCount == 0 && r[0].msg.Profile.DisabledProfileCount == 0);

  // Switch MPE on: an enabled report is broadcast and the engine follows.
  rig.out.clear();
  ms::ProfileMessageFields on{};
  on.Type = ms::MessageType::SetProfileOn;
  on.SourceMuid = kMe;
  on.DestinationMuid = kSynthMuid;
  const uint8_t mpe[5] = {0x7D, 0x00, 0x00, 0x41, 0x01};
  std::copy(mpe, mpe + 5, on.ProfileId);
  rig.deliver(buf, ms::BuildProfileMessage(on, buf, sizeof buf));
  const auto rep = rig.ofType(ms::MessageType::ProfileEnabledReport);
  CHECK(rep.size() == 1);
  if (!rep.empty()) {
    CHECK(rep[0].msg.DestinationMuid == ms::MuidBroadcast);
    CHECK(std::equal(mpe, mpe + 5, rep[0].msg.Profile.ProfileId));
  }
  rig.runAudio();
  CHECK(rig.inst.engine().mpe());
  CHECK(rig.inst.profileOn(Instrument::kProfileMpe));

  // Clock-follow off, then MIDI clock no longer moves the tempo.
  rig.out.clear();
  ms::ProfileMessageFields off = on;
  off.Type = ms::MessageType::SetProfileOff;
  off.ProfileId[4] = 0x03;
  rig.deliver(buf, ms::BuildProfileMessage(off, buf, sizeof buf));
  CHECK(rig.ofType(ms::MessageType::ProfileDisabledReport).size() == 1);
  rig.runAudio();
  CHECK(!rig.inst.engine().clockFollow());

  // Unknown profile: NAK.
  rig.out.clear();
  on.ProfileId[4] = 0x09;
  rig.deliver(buf, ms::BuildProfileMessage(on, buf, sizeof buf));
  CHECK(rig.ofType(ms::MessageType::Nak).size() == 1);
}

TEST(ci_pe_macro_focus_tracks_ui_selection_only) {
  Rig rig;
  rig.discover();
  const auto getFocus = [&] {
    const auto reply = rig.pe(ms::MessageType::PropertyGetDataInquiry, R"({"resource":"X-MacroFocus"})");
    CHECK(reply.ok);
    CHECK(reply.header["status"].asInt() == 200);
    return Json::parse(reply.body)["macro"].asInt();
  };
  CHECK(getFocus() == 0);
  rig.inst.selectMacroFromUi(31);
  CHECK(getFocus() == 32);
  rig.inst.setMacro(2, 0.5f);
  CHECK(getFocus() == 32);
  rig.inst.selectMacroFromUi(-1);
  CHECK(getFocus() == 0);
}

TEST(ci_pe_capabilities_and_foundational_resources) {
  Rig rig;
  rig.discover();
  rig.out.clear();
  uint8_t buf[64];
  size_t n = ms::WriteCommonHeader(buf, sizeof buf, 0x7F, ms::MessageType::PropertyExchangeCapabilitiesInquiry, kMe, kSynthMuid);
  buf[n++] = 1;
  buf[n++] = 0;
  buf[n++] = 0;
  rig.deliver(buf, n);
  const auto caps = rig.ofType(ms::MessageType::PropertyExchangeCapabilitiesReply);
  CHECK(caps.size() == 1);
  if (!caps.empty()) CHECK(caps[0].payload[13] == 4);

  auto r = rig.pe(ms::MessageType::PropertyGetDataInquiry, R"({"resource":"ResourceList"})");
  CHECK(r.ok);
  CHECK(r.header["status"].asInt() == 200);
  const Json list = Json::parse(r.body);
  CHECK(list.isArray() && list.size() == 8);
  bool hasMacroFocus = false;
  for (const auto& e : list.items())
    if (e["resource"].asString() == "X-MacroFocus") hasMacroFocus = true;
  CHECK(hasMacroFocus);
  bool hasPatch = false;
  for (const auto& e : list.items())
    if (e["resource"].asString() == "X-Patch") hasPatch = e["canSubscribe"].asBool() && e["canSet"].asString() == "full";
  CHECK(hasPatch);

  r = rig.pe(ms::MessageType::PropertyGetDataInquiry, R"({"resource":"DeviceInfo"})");
  const Json info = Json::parse(r.body);
  CHECK(info["manufacturerId"][size_t(0)].asInt() == 0x7D);
  CHECK(info["family"].asString() == "Alembic");

  r = rig.pe(ms::MessageType::PropertyGetDataInquiry, R"({"resource":"ProgramList","resId":"presets","offset":2,"limit":3})");
  const Json progs = Json::parse(r.body);
  CHECK(progs.size() == 3);
  CHECK(r.header["totalCount"].asInt() == rig.inst.presets().size());
  CHECK(progs[size_t(0)]["bankPC"][size_t(2)].asInt() == 2);
  r = rig.pe(ms::MessageType::PropertyGetDataInquiry, R"({"resource":"ProgramList","resId":"unknown"})");
  CHECK(r.header["status"].asInt() == 404);

  r = rig.pe(ms::MessageType::PropertyGetDataInquiry, R"({"resource":"ChCtrlList"})");
  const Json ctrls = Json::parse(r.body);
  int nrpn = 0;
  for (const auto& c : ctrls.items()) nrpn += c["ctrlType"].asString() == "nrpn";
  CHECK(nrpn == kMacroCount);
  const auto lists = [](const Json& list, const char* type, int index) {
    int n = 0;
    for (const auto& c : list.items())
      n += c["ctrlType"].asString() == type && c["ctrlIndex"][size_t(0)].asInt() == index;
    return n;
  };
  CHECK(lists(ctrls, "pnrc", 91) == 0);
  // Per-note controllers the patch routes are advertised, each once.
  for (int i = 0; i < 2; ++i) {
    PatchModule m;
    m.id = "pn" + std::to_string(i);
    m.type = "io.pernote";
    m.params = {{"kind", 0.f}, {"index", 91.f}};
    rig.inst.engine().edit().modules.push_back(std::move(m));
  }
  rig.inst.commitEdit();
  r = rig.pe(ms::MessageType::PropertyGetDataInquiry, R"({"resource":"ChCtrlList"})");
  CHECK(lists(Json::parse(r.body), "pnrc", 91) == 1);

  r = rig.pe(ms::MessageType::PropertyGetDataInquiry, R"({"resource":"ChannelList"})");
  const Json regularChannels = Json::parse(r.body);
  CHECK(regularChannels[size_t(0)]["programTitle"].asString() == "First Light");
  CHECK(regularChannels[size_t(0)]["links"][size_t(0)]["resource"].asString() == "ProgramList");
  CHECK(regularChannels[size_t(0)]["links"][size_t(0)]["resId"].asString() == "presets");

  rig.inst.setProfileFromUi(Instrument::kProfileMpe, true);
  r = rig.pe(ms::MessageType::PropertyGetDataInquiry, R"({"resource":"ChannelList"})");
  const Json profileChannels = Json::parse(r.body);
  const Json& zone = profileChannels[size_t(0)];
  CHECK(zone["channel"].asInt() == 1);
  CHECK(zone["clusterChannelStart"].asInt() == 2);
  CHECK(zone["clusterLength"].asInt() == 15);
  CHECK(zone["clusterType"].asString() == "profile");

  r = rig.pe(ms::MessageType::PropertyGetDataInquiry, R"({"resource":"NoSuchThing"})");
  CHECK(r.header["status"].asInt() == 404);
  CHECK(r.body.empty());
  r = rig.pe(ms::MessageType::PropertyGetDataInquiry, "not json");
  CHECK(r.header["status"].asInt() == 400);
}

TEST(ci_channel_list_reports_note_parts_and_mpe_on_all_channels) {
  Rig rig;
  Patch patch;
  const auto first = patch.addNoteIn(0, 0), second = patch.addNoteIn(0, 0);
  patch.find(first)->params["channel"] = 0;
  patch.find(second)->params["channel"] = 7;
  rig.inst.loadPatch(patch);
  rig.inst.setProfileFromUi(Instrument::kProfileMpe, true);
  const auto reply = rig.pe(ms::MessageType::PropertyGetDataInquiry, R"({"resource":"ChannelList"})");
  const Json channels = Json::parse(reply.body);
  CHECK(channels.size() == 2);
  CHECK(channels[size_t(0)]["title"].asString() == first);
  CHECK(channels[size_t(0)]["channel"].asInt() == 1);
  CHECK(channels[size_t(0)]["clusterLength"].asInt() == 15);
  CHECK(channels[size_t(1)]["title"].asString() == second);
  CHECK(channels[size_t(1)]["channel"].asInt() == 7);
  CHECK(channels[size_t(1)]["clusterLength"].isNull());
}

TEST(ci_pe_large_reply_is_chunked_to_the_peer_limit) {
  Rig rig;
  rig.discover(256);  // a small device
  const auto r = rig.pe(ms::MessageType::PropertyGetDataInquiry, R"({"resource":"X-ModuleCatalog"})");
  CHECK(r.ok);
  CHECK_MSG(r.chunks > 50, "%d chunks", r.chunks);
  std::string err;
  const Json cat = Json::parse(r.body, &err);
  CHECK_MSG(err.empty(), "%s", err.c_str());
  CHECK(cat.size() == moduleRegistry().size());
  CHECK(cat[size_t(0)]["params"].size() > 0);
}

TEST(ci_pe_set_params_and_patch) {
  Rig rig;
  rig.discover();
  // Partial set with JSON pointer keys, including a macro.
  auto r = rig.pe(ms::MessageType::PropertySetDataInquiry, R"({"resource":"X-ParamValues","setPartial":true})",
                  R"({"/flt.cutoff":2345,"/macro.3":0.75})");
  CHECK(r.header["status"].asInt() == 200);
  CHECK(std::fabs(rig.inst.engine().param("flt", "cutoff") - 2345) < 0.01f);
  rig.runAudio();
  CHECK(std::fabs(rig.inst.engine().macro(2) - 0.75f) < 1e-4f);

  // All or nothing: one bad key and nothing changes.
  r = rig.pe(ms::MessageType::PropertySetDataInquiry, R"({"resource":"X-ParamValues","setPartial":true})",
             R"({"flt.cutoff":500,"flt.nope":1})");
  CHECK(r.header["status"].asInt() == 400);
  CHECK(std::fabs(rig.inst.engine().param("flt", "cutoff") - 2345) < 0.01f);

  // Read-only resource.
  r = rig.pe(ms::MessageType::PropertySetDataInquiry, R"({"resource":"DeviceInfo"})", "{}");
  CHECK(r.header["status"].asInt() == 405);

  // A whole patch, sent in many small chunks.
  Patch p = rig.inst.presets().at(rig.inst.presets().find("Echo Pluck")).patch;
  p.name = "Sent over PE";
  const std::string body = p.toJson().dump();
  r = rig.pe(ms::MessageType::PropertySetDataInquiry, R"({"resource":"X-Patch"})", body, 100);
  CHECK(r.header["status"].asInt() == 200);
  CHECK(rig.inst.engine().patch().name == "Sent over PE");
  CHECK(rig.inst.engine().patch().find("penv") != nullptr);

  r = rig.pe(ms::MessageType::PropertyGetDataInquiry, R"({"resource":"X-Patch"})");
  CHECK(Json::parse(r.body)["name"].asString() == "Sent over PE");
}

TEST(ci_pe_round_trips_part_midi_routing) {
  Rig rig;
  rig.discover(256);
  Patch patch;
  patch.polyphony = 1;
  const auto first = patch.addNoteIn(0, 0), second = patch.addNoteIn(0, 100);
  rig.inst.loadPatch(patch);
  rig.inst.setInputSources({{"Keys", uint16_t{4}}, {"Pads", uint16_t{5}}});

  auto& engine = rig.inst.engine();
  engine.edit().find(first)->source = "Keys";
  engine.edit().find(second)->source = "Pads";
  rig.inst.commitEdit();
  CHECK(rig.inst.setParam(first, "channel", 4));
  CHECK(rig.inst.setParam(second, "channel", 9));

  const auto get = rig.pe(ms::MessageType::PropertyGetDataInquiry, R"({"resource":"X-Patch"})");
  CHECK(get.ok && get.header["status"].asInt() == 200 && get.chunks > 1);
  const Json wirePatch = Json::parse(get.body);
  const auto& modules = wirePatch["modules"];
  CHECK(modules[size_t(0)]["source"].asString() == "Keys");
  CHECK(modules[size_t(0)]["params"]["channel"].asInt() == 4);
  CHECK(modules[size_t(1)]["source"].asString() == "Pads");
  CHECK(modules[size_t(1)]["params"]["channel"].asInt() == 9);

  rig.inst.loadPatch(patch);  // Restore the unedited routing before sending it back.
  auto reply = rig.pe(ms::MessageType::PropertySetDataInquiry, R"({"resource":"X-Patch"})", get.body, 100);
  CHECK(reply.ok && reply.header["status"].asInt() == 200);

  const auto noteOn = [&](uint16_t source, uint8_t channel, uint8_t note) {
    Ump packet = m2NoteOn(channel - 1, note, 0xC000);
    packet.source = source;
    rig.inst.receiveUmp(packet);
  };
  noteOn(4, 9, 60);
  noteOn(5, 4, 61);
  rig.runAudio(1);
  CHECK(engine.gatedLanes() == 0);
  noteOn(4, 4, 62);
  noteOn(5, 9, 67);
  rig.runAudio(1);
  CHECK(engine.gatedLanes() == 0x3u);
  CHECK(engine.laneView(0).note == 62 && engine.laneView(1).note == 67);

  Json change = Json::object();
  change.set("/" + second + ".channel", 12);
  reply = rig.pe(ms::MessageType::PropertySetDataInquiry, R"({"resource":"X-ParamValues","setPartial":true})", change.dump());
  CHECK(reply.ok && reply.header["status"].asInt() == 200);
  reply = rig.pe(ms::MessageType::PropertyGetDataInquiry, R"({"resource":"ChannelList"})");
  const Json channels = Json::parse(reply.body);
  CHECK(reply.ok && reply.header["status"].asInt() == 200 && channels.size() == 2);
  CHECK(channels[size_t(0)]["channel"].asInt() == 4 && channels[size_t(1)]["channel"].asInt() == 12);

  noteOn(5, 9, 70);
  rig.runAudio(1);
  CHECK(engine.gatedLanes() == 0x1u);
  noteOn(5, 12, 71);
  rig.runAudio(1);
  CHECK(engine.gatedLanes() == 0x3u && engine.laneView(1).note == 71);
}

TEST(ci_pe_subscriptions_notify) {
  Rig rig;
  rig.discover();
  auto r = rig.pe(ms::MessageType::PropertySubscriptionInquiry, R"({"command":"start","resource":"X-ParamValues"})");
  CHECK(r.header["status"].asInt() == 200);
  const std::string paramSub = r.header["subscribeId"].asString();
  CHECK(!paramSub.empty());
  r = rig.pe(ms::MessageType::PropertySubscriptionInquiry, R"({"command":"start","resource":"X-Patch"})");
  const std::string patchSub = r.header["subscribeId"].asString();
  r = rig.pe(ms::MessageType::PropertySubscriptionInquiry, R"({"command":"start","resource":"ProgramList"})");
  CHECK(r.header["status"].asInt() == 404);
  CHECK(rig.inst.ci().subscriberCount("X-ParamValues") == 1);

  // A parameter change: one partial notification with just that key.
  rig.inst.tick();  // baseline
  rig.out.clear();
  rig.inst.setParam("env", "a", 0.5f);
  std::this_thread::sleep_for(std::chrono::milliseconds(120));
  rig.inst.tick();
  auto n = rig.collect(static_cast<uint8_t>(ms::MessageType::PropertySubscriptionInquiry), -1);
  CHECK(n.ok);
  CHECK(n.header["command"].asString() == "partial");
  CHECK(n.header["subscribeId"].asString() == paramSub);
  const Json changed = Json::parse(n.body);
  CHECK(changed.size() == 1);
  CHECK(std::fabs(changed["/env.a"].asNumber() - 0.5) < 1e-6);

  // A program change: full patch to X-Patch subscribers, full values to param subscribers.
  rig.out.clear();
  rig.inst.loadProgram(rig.inst.presets().find("Tape Memory"));
  int patchFull = 0, valuesFull = 0;
  for (const auto& s : rig.out) {
    if (s.msg.Type != ms::MessageType::PropertySubscriptionInquiry || s.msg.PropertyExchange.ChunkNumber != 1) continue;
    const auto& p = s.msg.PropertyExchange;
    const Json h = Json::parse(std::string(s.payload.begin() + p.HeaderOffset, s.payload.begin() + p.HeaderOffset + p.HeaderByteCount));
    if (h["subscribeId"].asString() == patchSub && h["command"].asString() == "full") ++patchFull;
    if (h["subscribeId"].asString() == paramSub && h["command"].asString() == "full") ++valuesFull;
  }
  CHECK(patchFull == 1);
  CHECK(valuesFull == 1);

  // End it.
  r = rig.pe(ms::MessageType::PropertySubscriptionInquiry, "{\"command\":\"end\",\"subscribeId\":\"" + paramSub + "\"}");
  CHECK(r.header["status"].asInt() == 200);
  CHECK(rig.inst.ci().subscriberCount("X-ParamValues") == 0);
}

TEST(ci_over_ump_sysex7_and_program_change) {
  Rig rig;
  // Discovery carried in UMP SysEx7 packets on group 2.
  ms::DiscoveryReplyFields f{};
  f.SourceMuid = kMe;
  f.DestinationMuid = ms::MuidBroadcast;
  f.ReceivableMaximumSysExSize = 4096;
  uint8_t buf[64];
  const size_t n = ms::BuildDiscovery(f, buf, sizeof buf);
  for (const Ump& p : ci::packetizeSysEx7(2, buf, n, 5)) rig.inst.receiveUmp(p);
  rig.inst.tick();
  const auto r = rig.ofType(ms::MessageType::DiscoveryReply);
  CHECK(r.size() == 1 && r[0].group == 2 && r[0].source == 5);

  // Reassembly survives interleaving with another endpoint.
  std::vector<uint8_t> big(1000);
  for (size_t i = 0; i < big.size(); ++i) big[i] = uint8_t(i * 7 & 0x7F);
  const auto a = ci::packetizeSysEx7(0, big.data(), big.size(), 1);
  const auto b = ci::packetizeSysEx7(0, buf, n, 2);
  ci::SysEx7Assembler asmb;
  std::vector<uint8_t> got;
  int done = 0;
  for (size_t i = 0; i < a.size(); ++i) {
    if (asmb.feed(a[i], got)) {
      ++done;
      CHECK(got == big);
    }
    if (i < b.size() && asmb.feed(b[i], got)) {
      ++done;
      CHECK(got.size() == n);
    }
  }
  CHECK(done == 2);

  // MIDI 2.0 program change (bank 0) loads the preset at that index.
  rig.inst.receiveUmp(m2ProgramChange(0, 3, true, 0, 0));
  rig.runAudio(1);
  rig.inst.tick();
  CHECK(rig.inst.program() == 3);
  CHECK(rig.inst.engine().patch().name == rig.inst.presets().at(3).patch.name);
}

TEST(ci_pe_declines_unadvertised_flow_control_and_encoding) {
  Rig rig;
  rig.discover();
  auto reply = rig.pe(ms::MessageType::PropertyGetDataInquiry, R"({"resource":"DeviceInfo","flowControl":true})");
  CHECK(reply.header["status"].asInt() == 406);
  reply = rig.pe(ms::MessageType::PropertyGetDataInquiry, R"({"resource":"DeviceInfo","mutualEncoding":"Mcoded7"})");
  CHECK(reply.header["status"].asInt() == 415);
}
