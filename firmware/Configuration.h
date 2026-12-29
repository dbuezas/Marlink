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

// http://marlink.local, and the name of the WiFi network it opens while it has none to join.
#ifndef DEVICE_NAME
#define DEVICE_NAME "marlink"
#endif

// Files listed from the SD card. Each takes some 130 bytes of RAM, and as much again while the list is sent.
#ifdef ESP8266
#define MAX_FILES 64
#else
#define MAX_FILES 128
#endif
