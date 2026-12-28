// The few choices to make at build time. Everything else has one good default.
#pragma once
#include "boards.h"

// The board Marlink runs on, one of boards.h.
#ifndef BOARD
#define BOARD BOARD_BTT_ESP32U
#endif

// Tried in this order until Marlin answers.
#define PRINTER_BAUD_RATES 115200, 250000, 500000, 1000000, 2000000

// http://marlink.local, and the name of the WiFi network it opens while it has none to join.
#define DEVICE_NAME "marlink"

// Files listed from the SD card. Each takes about 280 bytes of RAM.
#define MAX_FILES 128
