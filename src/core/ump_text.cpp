// Ported from MIDI2Sound (src/common/ump_text.cpp) with Alembic's Ump field names.
#include "core/ump_text.h"

#include <cstdarg>
#include <cstdio>

namespace alembic {
namespace {

float unit7(uint32_t v) { return float(v & 0x7F) / 127.0f; }
float unit16f(uint32_t v) { return unit16(uint16_t(v & 0xFFFF)); }
float bipolar14(uint32_t v) { return (float(v & 0x3FFF) - 8192.0f) / 8192.0f; }

std::string fmt(const char* f, ...) {
  char buf[512];
  va_list args;
  va_start(args, f);
  std::vsnprintf(buf, sizeof(buf), f, args);
  va_end(args);
  return buf;
}

const char* midi2OpName(uint8_t op) {
  switch (op) {
    case 0x0: return "RegPerNoteCtl";
    case 0x1: return "AsgPerNoteCtl";
    case 0x2: return "RPN";
    case 0x3: return "NRPN";
    case 0x4: return "RelRPN";
    case 0x5: return "RelNRPN";
    case 0x6: return "PerNotePB";
    case 0x8: return "NoteOff";
    case 0x9: return "NoteOn";
    case 0xA: return "PolyPressure";
    case 0xB: return "CC";
    case 0xC: return "ProgramChange";
    case 0xD: return "ChanPressure";
    case 0xE: return "PitchBend";
    case 0xF: return "PerNoteMgmt";
    default: return "Reserved";
  }
}

const char* midi1OpName(uint8_t op) {
  switch (op) {
    case 0x8: return "NoteOff";
    case 0x9: return "NoteOn";
    case 0xA: return "PolyPressure";
    case 0xB: return "CC";
    case 0xC: return "ProgramChange";
    case 0xD: return "ChanPressure";
    case 0xE: return "PitchBend";
    default: return "Invalid";
  }
}

const char* systemName(uint8_t status) {
  switch (status) {
    case 0xF1: return "MTC QuarterFrame";
    case 0xF2: return "SongPosition";
    case 0xF3: return "SongSelect";
    case 0xF6: return "TuneRequest";
    case 0xF8: return "TimingClock";
    case 0xFA: return "Start";
    case 0xFB: return "Continue";
    case 0xFC: return "Stop";
    case 0xFE: return "ActiveSensing";
    case 0xFF: return "Reset";
    default: return "SystemReserved";
  }
}

const char* streamName(uint16_t status) {
  switch (status) {
    case 0x00: return "EndpointDiscovery";
    case 0x01: return "EndpointInfo";
    case 0x02: return "DeviceIdentity";
    case 0x03: return "EndpointName";
    case 0x04: return "ProductInstanceId";
    case 0x05: return "StreamConfigRequest";
    case 0x06: return "StreamConfigNotify";
    case 0x10: return "FunctionBlockDiscovery";
    case 0x11: return "FunctionBlockInfo";
    case 0x12: return "FunctionBlockName";
    case 0x20: return "StartOfClip";
    case 0x21: return "EndOfClip";
    default: return "StreamReserved";
  }
}

const char* sysexForm(uint8_t s) {
  switch (s) {
    case 0: return "Complete";
    case 1: return "Start";
    case 2: return "Continue";
    case 3: return "End";
    default: return "?";
  }
}

// Append the ASCII-ish payload bytes carried in a 128-bit stream/flex text message.
std::string textBytes(const Ump& p, int firstByte) {
  std::string s;
  for (int i = firstByte; i < 16; ++i) {
    const uint8_t b = static_cast<uint8_t>(p.w[i / 4] >> (24 - 8 * (i % 4)));
    if (b == 0) continue;
    s += (b >= 0x20 && b < 0x7F) ? static_cast<char>(b) : '.';
  }
  return s;
}

}  // namespace

bool decodeKeySignature(const Ump& p, KeySignature& out) {
  if (p.words != 4 || umpMt(p) != 0xD || ((p.w[0] >> 22) & 3) != 0 || umpByte2(p) != 0 || umpByte3(p) != 5)
    return false;
  const uint8_t addr = uint8_t((p.w[0] >> 20) & 3);
  const uint8_t tonic = uint8_t((p.w[1] >> 24) & 15);
  if (addr > 1 || tonic > 7) return false;
  const int sfNibble = int((p.w[1] >> 28) & 15);
  const int sf = sfNibble >= 8 ? sfNibble - 16 : sfNibble;
  out = {};
  out.sharpsFlats = sf;
  out.tonic = tonic;
  out.group = umpGroup(p);
  out.address = addr;
  out.channel = umpChannel(p);
  if (sf == -8) return true;
  // Natural pitch classes, ordered A B C D E F G; accidentals follow the circle of fifths.
  static constexpr int natural[] = {9, 11, 0, 2, 4, 5, 7};
  static constexpr int sharpOrder[] = {5, 2, 6, 3, 0, 4, 1};  // F C G D A E B
  static constexpr int flatOrder[] = {1, 4, 0, 3, 6, 2, 5};   // B E A D G C F
  int accidental[7] = {};
  for (int i = 0; i < (sf < 0 ? -sf : sf); ++i) accidental[sf < 0 ? flatOrder[i] : sharpOrder[i]] = sf < 0 ? -1 : 1;
  for (int i = 0; i < 7; ++i) out.pitchClasses |= uint16_t(1u << ((natural[i] + accidental[i] + 12) % 12));
  if (tonic) out.tonicPitchClass = (natural[tonic - 1] + accidental[tonic - 1] + 12) % 12;
  return true;
}

const char* ciMessageName(uint8_t subId2) {
  switch (subId2) {
    case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: return "Protocol Negotiation (deprecated)";
    case 0x20: return "Profile Inquiry";
    case 0x21: return "Reply to Profile Inquiry";
    case 0x22: return "Set Profile On";
    case 0x23: return "Set Profile Off";
    case 0x24: return "Profile Enabled Report";
    case 0x25: return "Profile Disabled Report";
    case 0x26: return "Profile Added Report";
    case 0x27: return "Profile Removed Report";
    case 0x28: return "Profile Details Inquiry";
    case 0x29: return "Reply to Profile Details";
    case 0x2F: return "Profile Specific Data";
    case 0x30: return "Inquiry: PE Capabilities";
    case 0x31: return "Reply to PE Capabilities";
    case 0x34: return "Inquiry: Get Property Data";
    case 0x35: return "Reply to Get Property Data";
    case 0x36: return "Inquiry: Set Property Data";
    case 0x37: return "Reply to Set Property Data";
    case 0x38: return "Subscription";
    case 0x39: return "Reply to Subscription";
    case 0x3F: return "Notify";
    case 0x40: return "Inquiry: Process Inquiry Capabilities";
    case 0x41: return "Reply to Process Inquiry Capabilities";
    case 0x42: return "Inquiry: MIDI Message Report";
    case 0x43: return "Reply to MIDI Message Report";
    case 0x44: return "End of MIDI Message Report";
    case 0x70: return "Discovery";
    case 0x71: return "Reply to Discovery";
    case 0x72: return "Inquiry: Endpoint";
    case 0x73: return "Reply to Endpoint";
    case 0x7D: return "ACK";
    case 0x7E: return "Invalidate MUID";
    case 0x7F: return "NAK";
    default: return "unknown MIDI-CI message";
  }
}

std::string midiNoteName(uint8_t note) {
  static const char* kNames[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
  return fmt("%s%d", kNames[note % 12], static_cast<int>(note / 12) - 1);
}

std::string umpHex(const Ump& p) {
  std::string s;
  for (int i = 0; i < p.words && i < 4; ++i) {
    if (i) s += ' ';
    s += fmt("%08X", p.w[i]);
  }
  return s;
}

std::string umpTypeName(const Ump& p) {
  const uint8_t mt = umpMt(p);
  switch (mt) {
    case 0x0: return "Utility";
    case 0x1: return "System";
    case 0x2: return std::string("M1 ") + midi1OpName(umpStatus(p));
    case 0x3: return "SysEx7";
    case 0x4: return std::string("M2 ") + midi2OpName(umpStatus(p));
    case 0x5: return "Data128";
    case 0xD: return "Flex";
    case 0xF: return std::string("Stream ") + streamName(static_cast<uint16_t>((p.w[0] >> 16) & 0x3FF));
    default: return fmt("Reserved MT%X", mt);
  }
}

std::string umpDescribe(const Ump& p) {
  const uint8_t mt = umpMt(p);
  const uint8_t g = umpGroup(p);
  const uint8_t op = umpStatus(p);
  const uint8_t ch = umpChannel(p) + 1;

  switch (mt) {
    case 0x0: {
      const uint16_t v = static_cast<uint16_t>(p.w[0] & 0xFFFF);
      switch (op) {
        case 0x0: return "NOOP";
        case 0x1: return fmt("JR Clock 0x%04X", v);
        case 0x2: return fmt("JR Timestamp 0x%04X", v);
        case 0x3: return fmt("DeltaClockstamp TPQ %u", v);
        case 0x4: return fmt("DeltaClockstamp %u", p.w[0] & 0xFFFFF);
        default: return fmt("Utility status %X", op);
      }
    }
    case 0x1: {
      const uint8_t status = static_cast<uint8_t>((p.w[0] >> 16) & 0xFF);
      const uint8_t d1 = umpByte2(p) & 0x7F;
      const uint8_t d2 = umpByte3(p) & 0x7F;
      if (status == 0xF2) return fmt("G%u SongPosition %u", g, d1 | (d2 << 7));
      if (status == 0xF1 || status == 0xF3) return fmt("G%u %s %u", g, systemName(status), d1);
      return fmt("G%u %s", g, systemName(status));
    }
    case 0x2: {
      const uint8_t d1 = umpByte2(p) & 0x7F;
      const uint8_t d2 = umpByte3(p) & 0x7F;
      switch (op) {
        case 0x8:
        case 0x9:
          return fmt("G%u Ch%u %s n=%u (%s) vel=%u", g, ch, midi1OpName(op), d1, midiNoteName(d1).c_str(), d2);
        case 0xA:
          return fmt("G%u Ch%u PolyPressure n=%u (%s) %u (%.1f%%)", g, ch, d1, midiNoteName(d1).c_str(), d2,
                     unit7(d2) * 100.0f);
        case 0xB: return fmt("G%u Ch%u CC#%u = %u", g, ch, d1, d2);
        case 0xC: return fmt("G%u Ch%u ProgramChange %u", g, ch, d1);
        case 0xD: return fmt("G%u Ch%u ChanPressure %u (%.1f%%)", g, ch, d1, unit7(d1) * 100.0f);
        case 0xE: {
          const uint32_t v = d1 | (static_cast<uint32_t>(d2) << 7);
          return fmt("G%u Ch%u PitchBend %u (%+.4f)", g, ch, v, bipolar14(v));
        }
        default: return fmt("G%u Ch%u M1 status %X", g, ch, op);
      }
    }
    case 0x3: {
      const uint8_t n = static_cast<uint8_t>((p.w[0] >> 16) & 0xF);
      std::string s = fmt("G%u SysEx7 %s n=%u :", g, sysexForm(op), n);
      for (int i = 0; i < n && i < 6; ++i) {
        const int byteIndex = 2 + i;  // bytes 2..7 of the 64-bit packet
        const uint8_t b = static_cast<uint8_t>(p.w[byteIndex / 4] >> (24 - 8 * (byteIndex % 4)));
        s += fmt(" %02X", b);
      }
      // First packet of a MIDI-CI message: 7E <device id> 0D <sub-id#2>.
      const uint8_t b0 = static_cast<uint8_t>(p.w[0] >> 8), b2 = static_cast<uint8_t>(p.w[1] >> 24),
                    b3 = static_cast<uint8_t>(p.w[1] >> 16);
      if ((op == 0 || op == 1) && n >= 4 && b0 == 0x7E && b2 == 0x0D) s += fmt("  [MIDI-CI %s]", ciMessageName(b3));
      return s;
    }
    case 0x4: {
      const uint8_t b2 = umpByte2(p);
      const uint8_t b3 = umpByte3(p);
      const uint32_t v = p.w[1];
      switch (op) {
        case kOpNoteOn:
        case kOpNoteOff:
          return fmt("G%u Ch%u %s n=%u (%s) vel=0x%04X (%.1f%%) attr=%u/0x%04X", g, ch, midi2OpName(op), b2 & 0x7F,
                     midiNoteName(b2 & 0x7F).c_str(), v >> 16, unit16f(v >> 16) * 100.0f, b3, v & 0xFFFF);
        case kOpPolyPressure:
          return fmt("G%u Ch%u PolyPressure n=%u (%s) 0x%08X (%.2f%%)", g, ch, b2 & 0x7F,
                     midiNoteName(b2 & 0x7F).c_str(), v, unit32(v) * 100.0f);
        case kOpControlChange:
          return fmt("G%u Ch%u CC#%u = 0x%08X (%.2f%%)", g, ch, b2 & 0x7F, v, unit32(v) * 100.0f);
        case kOpProgramChange: {
          const bool bankValid = (b3 & 1) != 0;
          const uint8_t prog = static_cast<uint8_t>(v >> 24) & 0x7F;
          if (bankValid)
            return fmt("G%u Ch%u ProgramChange %u bank %u:%u", g, ch, prog, (v >> 8) & 0x7F, v & 0x7F);
          return fmt("G%u Ch%u ProgramChange %u", g, ch, prog);
        }
        case kOpChannelPressure:
          return fmt("G%u Ch%u ChanPressure 0x%08X (%.2f%%)", g, ch, v, unit32(v) * 100.0f);
        case kOpPitchBend:
          return fmt("G%u Ch%u PitchBend 0x%08X (%+.5f)", g, ch, v, bipolar32(v));
        case kOpPerNoteBend:
          return fmt("G%u Ch%u PerNotePB n=%u (%s) 0x%08X (%+.5f)", g, ch, b2 & 0x7F, midiNoteName(b2 & 0x7F).c_str(),
                     v, bipolar32(v));
        case kOpRegPerNoteCtrl:
        case kOpAsgPerNoteCtrl:
          return fmt("G%u Ch%u %s n=%u (%s) idx=%u 0x%08X (%.2f%%)", g, ch, midi2OpName(op), b2 & 0x7F,
                     midiNoteName(b2 & 0x7F).c_str(), b3, v, unit32(v) * 100.0f);
        case kOpRegCtrl:
        case kOpAsgCtrl:
          return fmt("G%u Ch%u %s bank=%u idx=%u 0x%08X (%.2f%%)", g, ch, midi2OpName(op), b2 & 0x7F, b3 & 0x7F, v,
                     unit32(v) * 100.0f);
        case kOpRelRegCtrl:
        case kOpRelAsgCtrl:
          return fmt("G%u Ch%u %s bank=%u idx=%u %+d", g, ch, midi2OpName(op), b2 & 0x7F, b3 & 0x7F,
                     static_cast<int32_t>(v));
        case kOpPerNoteMgmt:
          return fmt("G%u Ch%u PerNoteMgmt n=%u (%s)%s%s", g, ch, b2 & 0x7F, midiNoteName(b2 & 0x7F).c_str(),
                     (b3 & 0x2) ? " Detach" : "", (b3 & 0x1) ? " Reset" : "");
        default: return fmt("G%u Ch%u M2 op %X 0x%08X", g, ch, op, v);
      }
    }
    case 0x5: {
      if (op <= 3) {
        const uint8_t n = static_cast<uint8_t>((p.w[0] >> 16) & 0xF);
        return fmt("G%u SysEx8 %s n=%u stream=%u", g, sysexForm(op), n, umpByte2(p));
      }
      if (op == 8) return fmt("G%u MDS Header id=%u", g, (p.w[0] >> 16) & 0xF);
      if (op == 9) return fmt("G%u MDS Payload id=%u", g, (p.w[0] >> 16) & 0xF);
      return fmt("G%u Data128 status %X", g, op);
    }
    case 0xD: {
      const uint8_t bank = umpByte2(p);
      const uint8_t status = umpByte3(p);
      if (bank == 0x00) {
        switch (status) {
          case 0x00: return fmt("G%u Flex SetTempo %u (10ns/qn) = %.2f BPM", g, p.w[1],
                                p.w[1] ? 6.0e9 / static_cast<double>(p.w[1]) : 0.0);
          case 0x01: return fmt("G%u Flex TimeSig %u/%u", g, p.w[1] >> 24, 1u << ((p.w[1] >> 16) & 0xFF));
          case 0x02: return fmt("G%u Flex Metronome", g);
          case 0x05: {
            KeySignature k;
            if (!decodeKeySignature(p, k)) return fmt("G%u Flex KeySignature invalid", g);
            static const char* names[] = {"unknown", "A", "B", "C", "D", "E", "F", "G"};
            const char* accidental = "";
            if (k.tonic && k.tonicPitchClass >= 0) {
              static const int natural[] = {9, 11, 0, 2, 4, 5, 7};
              int delta = (k.tonicPitchClass - natural[k.tonic - 1] + 12) % 12;
              accidental = delta == 1 ? "#" : (delta == 11 ? "b" : "");
            }
            const std::string scope = k.address == 1 ? "group" : fmt("ch%u", k.channel + 1);
            if (k.sharpsFlats == -8) return fmt("G%u Flex KeySignature %s, signature unknown (%s)", g, names[k.tonic], scope.c_str());
            return fmt("G%u Flex KeySignature %s%s, %d sharps/flats (%s)", g, names[k.tonic], accidental, k.sharpsFlats, scope.c_str());
          }
          case 0x06: return fmt("G%u Flex ChordName", g);
          default: return fmt("G%u Flex setup status %02X", g, status);
        }
      }
      if (bank == 0x01 || bank == 0x02)
        return fmt("G%u Flex Text bank%u status%02X \"%s\"", g, bank, status, textBytes(p, 4).c_str());
      return fmt("G%u Flex bank %02X status %02X", g, bank, status);
    }
    case 0xF: {
      const uint8_t form = static_cast<uint8_t>((p.w[0] >> 26) & 0x3);
      const uint16_t status = static_cast<uint16_t>((p.w[0] >> 16) & 0x3FF);
      std::string s = fmt("Stream %s form=%u", streamName(status), form);
      switch (status) {
        case 0x00: s += fmt(" UMP v%u.%u filter=0x%02X", umpByte2(p), umpByte3(p), p.w[1] & 0xFF); break;
        case 0x01:
          s += fmt(" UMP v%u.%u FBs=%u%s M2=%u M1=%u", umpByte2(p), umpByte3(p), (p.w[1] >> 24) & 0x7F,
                   (p.w[1] >> 31) ? " static" : "", (p.w[1] >> 9) & 1, (p.w[1] >> 8) & 1);
          break;
        case 0x03:
        case 0x04: s += " \"" + textBytes(p, 2) + "\""; break;
        case 0x05:
        case 0x06: s += fmt(" protocol=%u JRrx=%u JRtx=%u", umpByte2(p), (umpByte3(p) >> 1) & 1, umpByte3(p) & 1); break;
        case 0x11: s += fmt(" FB%u groups %u+%u", umpByte2(p) & 0x7F, (p.w[1] >> 16) & 0xFF, (p.w[1] >> 8) & 0xFF); break;
        case 0x12: s += fmt(" FB%u \"%s\"", umpByte3(p), textBytes(p, 3).c_str()); break;
        default: break;
      }
      return s;
    }
    default: return fmt("Reserved MT%X", mt);
  }
}

}  // namespace alembic
