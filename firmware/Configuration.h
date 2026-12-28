// The few choices to make at build time. Everything else has one good default.
#pragma once
#include "boards.h"

// Your own settings, in a file that git ignores. For example a WiFi network to join from the first start:
//   #define WIFI_NAME "My network"
//   #define WIFI_PASSWORD "secret"
// The password ends up in the firmware file, so do not share a firmware built with it.
#if __has_include("Configuration_local.h")
#include "Configuration_local.h"
#endif

// The board Marlink runs on, one of boards.h.
#ifndef BOARD
#define BOARD BOARD_BTT_ESP32U
#endif

// Tried in this order until Marlin answers.
#define PRINTER_BAUD_RATES 115200, 250000, 500000, 1000000, 2000000, 3000000, 4000000, 5000000, 8000000

// http://marlink.local, and the name of the WiFi network it opens while it has none to join.
#define DEVICE_NAME "marlink"

// Files listed from the SD card. Each takes about 280 bytes of RAM.
#define MAX_FILES 128
