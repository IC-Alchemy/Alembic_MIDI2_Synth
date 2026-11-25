#pragma once
#include <cstdint>
#include <deque>
#include <vector>

extern "C" {
#include "midici/midici.h"
#include "midici/responder.h"
#include "instrument/settings.h"
}

namespace lpshim {
extern std::deque<std::vector<uint8_t>> outbox;  // what the firmware sent
extern midici_handler_fn handler;                 // the firmware's receive entry
extern uint32_t muid;
}  // namespace lpshim

namespace lp_pe {
uint8_t subscriptions();
}
