// Boards and their pins. BOARD in Configuration.h picks one. Their pins are in esp32/pins.hpp.
// How to wire and flash many boards: https://esp3d.io/esp3d/version-3x/hardware/
#pragma once

// Modules for the WiFi socket of BIGTREETECH mainboards. They differ only in the antenna.
#define BOARD_BTT_ESP32U 1  // antenna on a cable. Tested.
#define BOARD_BTT_ESP32E 2  // antenna on the module. Not tested: the same pins as the ESP32U.

// Any development board with an ESP32 and 4 MB of flash or more (not S2, S3, C3 or C6), such as DevKitC V4, DevKit V1,
// NodeMCU-32S or Wemos D1 R32. The printer goes on its TX and RX pins. Not tested.
#define BOARD_ESP32_DEVKIT 3
