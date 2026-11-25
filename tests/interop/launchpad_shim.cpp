// Stand-ins for the Launchpad Pro MIDI 2.0 firmware's transport and platform,
// so its real MIDI-CI responder and Property Exchange code (responder.cpp,
// pe_session.cpp, ci_pe.c, ci_json.c, settings.c, scales.c) run on the host
// against Alembic's Initiator. Messages pass as whole payloads (7E .. without
// F0/F7), as midici.c would hand them over after reassembly.
#include "launchpad_shim.h"

#include <cstring>

extern "C" {
#include "midici/midici.h"
#include "platform/platform.h"
#include "ump/ump.h"
#include "app.h"
#include "instrument/io.h"
}

namespace lpshim {
std::deque<std::vector<uint8_t>> outbox;
midici_handler_fn handler = nullptr;
uint32_t muid = 0x0345678;
}  // namespace lpshim

extern "C" {
void midici_set_handler(midici_handler_fn fn) { lpshim::handler = fn; }
int midici_send_sysex(uint8_t, const uint8_t* data, uint16_t len) {
  if (len && data[0] == 0xF0) {
    ++data;
    --len;
  }
  if (len && data[len - 1] == 0xF7) --len;
  lpshim::outbox.emplace_back(data, data + len);
  return 0;
}
uint16_t midici_tx_pending(void) { return 0; }
uint16_t midici_tx_free_packets(void) { return CI_TX_QUEUE_PACKETS; }
uint8_t* midici_reply_buffer(uint16_t* capacity) {
  static uint8_t buf[CI_REPLY_BYTES];
  *capacity = CI_REPLY_BYTES;
  return buf;
}
uint32_t midici_muid(void) { return lpshim::muid; }
uint32_t midici_muid_regenerate(void) { return lpshim::muid = (lpshim::muid + 0x1111) & 0x0FFFFFFF; }
int midici_muid_valid(uint32_t m) { return m != 0 && m < 0x0FFFFF00u; }
void platform_product_instance_id(char out[25]) { std::strcpy(out, "LPP2-HOST"); }
int ump_stream_notify_function_block(uint8_t) { return 0; }
void app_sysex_event(u8, u8*, u16) {}
void io_flash_read(uint16_t, uint8_t* d, uint16_t n) { std::memset(d, 0xFF, n); }
void io_flash_write(uint16_t, const uint8_t*, uint16_t) {}
}
