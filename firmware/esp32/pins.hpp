// The pins of the board chosen in Configuration.h.
#pragma once
#include "../Configuration.h"

namespace board {
struct Pins {
  int uart, tx, rx;
};

#if BOARD == BOARD_BTT_ESP32U || BOARD == BOARD_ESP32_DEVKIT
inline constexpr Pins pins{.uart = 0, .tx = 1, .rx = 3};
#else
#error "Unknown BOARD in Configuration.h: see boards.h"
#endif
}  // namespace board
