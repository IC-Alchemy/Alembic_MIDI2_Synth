#include "core/midi_monitor.h"

#include <algorithm>

namespace alembic::monitor {

const char* const kCatNames[kCatCount] = {"Notes",    "Pressure", "CC/RPN/NRPN", "Pitch Bend",
                                          "Per-note", "Program",  "System",      "SysEx/Data",
                                          "Stream",   "Flex",     "Utility"};

Cat categorize(const Ump& p) {
  const uint8_t op = umpStatus(p);
  switch (umpMt(p)) {
    case 0x0: return kCatUtility;
    case 0x1: return kCatSystem;
    case 0x2:
      switch (op) {
        case 0x8:
        case 0x9: return kCatNotes;
        case 0xA:
        case 0xD: return kCatPressure;
        case 0xB: return kCatCC;
        case 0xC: return kCatProgram;
        case 0xE: return kCatPB;
        default: return kCatUtility;
      }
    case 0x3:
    case 0x5: return kCatSysEx;
    case 0x4:
      switch (op) {
        case kOpNoteOff:
        case kOpNoteOn: return kCatNotes;
        case kOpPolyPressure:
        case kOpChannelPressure: return kCatPressure;
        case kOpControlChange:
        case kOpRegCtrl:
        case kOpAsgCtrl:
        case kOpRelRegCtrl:
        case kOpRelAsgCtrl: return kCatCC;
        case kOpProgramChange: return kCatProgram;
        case kOpPitchBend: return kCatPB;
        case kOpRegPerNoteCtrl:
        case kOpAsgPerNoteCtrl:
        case kOpPerNoteBend:
        case kOpPerNoteMgmt: return kCatPerNote;
        default: return kCatUtility;
      }
    case 0xD: return kCatFlex;
    case 0xF: return kCatStream;
    default: return kCatUtility;
  }
}

// ---------------------------------------------------------------------------- Log

void Log::push(const Ump& p, uint64_t deltaUs, uint8_t cat) {
  if (paused) {
    ++skipped;
    return;
  }
  const uint64_t seq = stored_++;
  Entry& e = ring_[size_t(seq % kCap)];
  e.p = p;
  e.seq = seq;
  e.deltaUs = deltaUs;
  e.cat = cat;
  const uint64_t oldest = oldestSeq();
  size_t popped = 0;
  while (!filtered_.empty() && filtered_.front() < oldest) {
    filtered_.pop_front();
    ++popped;
  }
  if (cat < kCatCount && catOn[cat]) filtered_.push_back(seq);
  // A reader scrolled up keeps looking at the same packets as old ones fall off.
  if (!autoScroll && popped) topRow = std::max(0.0, topRow - double(popped));
}

void Log::rebuildFilter() {
  filtered_.clear();
  for (uint64_t s = oldestSeq(); s < stored_; ++s)
    if (catOn[at(s).cat]) filtered_.push_back(s);
}

void Log::clear() {
  stored_ = 0;
  filtered_.clear();
  topRow = 0;
  skipped = 0;
  autoScroll = true;
}

// ---------------------------------------------------------------------------- Monitor

void Monitor::ingest(const Ump& p, double now) {
  Live& L = live;
  const Cat c = categorize(p);
  const uint8_t mt = umpMt(p);
  ++L.total;
  L.words += p.words ? p.words : umpWordCount(mt);
  ++L.cat[c];
  if (mt == 0x2)
    ++L.mt2;
  else if (mt == 0x4)
    ++L.mt4;
  else
    ++L.other;

  const uint8_t grp = umpGroup(p);
  if (mt != 0x0 && mt != 0xF) L.grpFlash[grp] = now;

  KeySignature key;
  if (decodeKeySignature(p, key)) {
    L.keySignature = key;
    L.hasKeySignature = true;
  }

  if (mt == 0x2 || mt == 0x4) {
    const uint8_t ch = umpChannel(p);
    const uint8_t op = umpStatus(p);
    L.chFlash[ch] = now;
    auto controller = [&](uint8_t index, uint32_t value, bool m1) {
      CcState& cc = L.cc[index & 0x7F];
      cc.seen = true;
      cc.value = value;
      cc.ch = ch;
      cc.grp = grp;
      cc.m1 = m1;
      cc.time = now;
    };
    if (mt == 0x4) {
      const uint32_t v = p.w[1];
      switch (op) {
        case kOpControlChange: controller(umpByte2(p), v, false); break;
        case kOpChannelPressure: L.chanPressure[ch] = unit32(v); break;
        case kOpPitchBend: L.pitchBend[ch] = bipolar32(v); break;
        default: break;
      }
    } else {
      const uint8_t d1 = umpByte2(p) & 0x7F;
      const uint8_t d2 = umpByte3(p) & 0x7F;
      switch (op) {
        case 0xB: controller(d1, scale7To32(d2), true); break;
        case 0xD: L.chanPressure[ch] = float(d1) / 127.0f; break;
        case 0xE: L.pitchBend[ch] = (float(d1 | (uint32_t(d2) << 7)) - 8192.0f) / 8192.0f; break;
        default: break;
      }
    }
  }

  uint64_t delta = 0;
  if (L.havePrev && p.timeMicros >= L.prevTime) delta = p.timeMicros - L.prevTime;
  L.prevTime = p.timeMicros;
  L.havePrev = true;
  log.push(p, delta, uint8_t(c));
}

size_t Monitor::drain(Tap& tap, double now) {
  size_t n = 0;
  Ump p;
  while (tap.pop(p)) {
    ingest(p, now);
    ++n;
  }
  return n;
}

void Monitor::updateRates(double now) {
  Live& L = live;
  const double dt = now - L.rateTime;
  if (dt >= 0.5) {
    L.pps = double(L.total - L.rateTotal0) / dt;
    L.wps = double(L.words - L.rateWords0) / dt;
    L.rateTotal0 = L.total;
    L.rateWords0 = L.words;
    L.rateTime = now;
  }
}

void Monitor::reset() {
  log.clear();
  const double rateTime = live.rateTime;
  live = Live{};
  live.rateTime = rateTime;
}

}  // namespace alembic::monitor
