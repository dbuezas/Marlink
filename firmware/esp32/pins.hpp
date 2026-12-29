// The pins of the board chosen in Configuration.h.
#pragma once
#include "../Configuration.h"

namespace board {
struct Pins {
  int uart, tx, rx;
  // Uploads by SPI, for Marlin with BINARY_FILE_TRANSFER_SPI: it raises the ready pin while it listens. -1: not wired.
  int spiClock = -1, spiData = -1, spiSelect = -1, spiReady = -1;
};

// As in the names of the release's files.
#if BOARD == BOARD_BTT_ESP32U
inline constexpr char NAME[] = "btt-esp32u";
#elif BOARD == BOARD_BTT_ESP32E
inline constexpr char NAME[] = "btt-esp32e";
#elif BOARD == BOARD_ESP32_DEVKIT
inline constexpr char NAME[] = "esp32-devkit";
#endif

#if BOARD == BOARD_BTT_ESP32U || BOARD == BOARD_BTT_ESP32E
inline constexpr Pins pins{.uart = 0, .tx = 1, .rx = 3, .spiClock = 18, .spiData = 23, .spiSelect = 5, .spiReady = 4};
#elif BOARD == BOARD_ESP32_DEVKIT
inline constexpr Pins pins{.uart = 0, .tx = 1, .rx = 3};
#else
#error "Unknown BOARD in Configuration.h: see boards.h"
#endif
}  // namespace board
