# Marlink

Firmware that connects a [Marlin](https://marlinfw.org) 3D printer to WiFi, with a small, fast web dashboard. For ESP32 first, ESP8266 and WiFi SD card adapters later.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/dashboard-dark.png">
  <img alt="The dashboard: temperatures, controls, files and terminal" src="docs/dashboard-light.png">
</picture>

- **Uploads in a second.** A 3.66 MB Benchy is on the SD card in 1.2 s, or 0.5 s when compressed with [gcode-compress](https://github.com/dbuezas/gcode-compress).
- **Prints straight from Orca Slicer**, with "Upload and Print".
- **Home Assistant finds it by itself.** Nothing to install there.
- **Nothing to set up.** It finds the printer and its baud rate. You only tell it your WiFi.
- **A dashboard with what you need**: temperatures, moving the axes, files, progress and time left, pause, resume, cancel, and a terminal. It is 13 KB, so it opens at once, on the phone too.
- **Hard to break.** It updates over WiFi, and goes back to the previous version by itself if the new one crashes or cannot be reached.

## How fast

3DBenchy, 3.66 MB of G-code, from the computer to the SD card of my printer (BTT SKR 3, ESP32U module):

| Connection to the printer         | G-code | Compressed |
| --------------------------------- | -----: | ---------: |
| SPI                               |  1.2 s |      0.5 s |
| Serial, 8 Mbaud                   |  4.7 s |      0.9 s |
| Serial, 8 Mbaud, any Marlin (M28) |   40 s |          - |

The last row is calculated from a smaller file. At 115200 baud the serial port itself needs more than 5 minutes for this file, so raise the baud rate if you can.

SPI and big packets need a Marlin with [my changes](https://github.com/MarlinFirmware/Marlin/pull/29171), which are not in the official one yet, and SPI also a mainboard with an STM32H7. Marlink uses the fastest way your printer offers, by itself.

### Smaller files with gcode-compress

[gcode-compress](https://github.com/dbuezas/gcode-compress) is my companion tool that compresses the G-code in the slicer. Marlin unpacks it while it writes, so the file on the SD card is the original, byte for byte.

| 3DBenchy                         |    Size |              |
| -------------------------------- | ------: | -----------: |
| G-code                           | 3663 KB |              |
| G-code delta + heatshrink        |  705 KB | 5.2x smaller |
| G-code delta + deflate (default) |  594 KB | 6.2x smaller |

Compressing it takes about 0.05 s on a MacBook Air M5. Install it with `pipx install gcode-compress` and set it as post-processing script in OrcaSlicer, PrusaSlicer or Bambu Studio, or use [its OrcaSlicer plugin](https://github.com/dbuezas/gcode-compress#orcaslicer-plugin-no-install-needed). Marlin needs `BINARY_FILE_TRANSFER` and the decoders, which are part of the changes above.

## What you need

A printer with Marlin and an SD card, and one of these boards:

| `BOARD`              | Board                                                                                | Tested |
| -------------------- | ------------------------------------------------------------------------------------ | ------ |
| `BOARD_BTT_ESP32U`   | BIGTREETECH ESP32U, for the WiFi socket of their mainboards                          | Yes    |
| `BOARD_BTT_ESP32E`   | BIGTREETECH ESP32E, the same with the antenna on the module                          | No     |
| `BOARD_ESP32_DEVKIT` | ESP32 development boards: DevKitC V4, DevKit V1, NodeMCU-32S, Wemos D1 R32 and so on | No     |

Good to have in Marlin's `Configuration_adv.h`, none of it is required:

- `BINARY_FILE_TRANSFER`: much faster uploads.
- `EMERGENCY_PARSER`: cancel a print while it heats, and resume one with its head parked.
- `LONG_FILENAME_HOST_SUPPORT` and `LONG_FILENAME_WRITE_SUPPORT`: files keep their long names.

## Install

1. Download `marlink-<your board>-usb.bin` from the [releases](https://github.com/dbuezas/Marlink/releases).
2. Connect the board to your computer by USB, **not plugged into the printer**. The BIGTREETECH modules have no USB port: they need a 3.3 V USB to serial adapter on TX, RX and GND, and IO0 connected to GND while they start.
3. Open Espressif's [web flasher](https://espressif.github.io/esptool-js/) in Chrome, connect, and write the file at address `0x0`.
4. Put the board into the printer. For a development board, connect GND to GND, its TX to the RX of a free serial port of the mainboard, and its RX to the TX. Power it from the mainboard's 5 V on its 5V (VIN) pin, never from there and USB at the same time. The ESP32's other pins only stand 3.3 V. ESP3D's documentation shows [the pinout of many boards](https://esp3d.io/esp3d/version-3x/hardware/), and the wiring is the same for Marlink.
5. Join the WiFi network **marlink**, open <http://192.168.4.1>, and enter the name and password of your own network.
6. Open <http://marlink.local>.

The serial port must be enabled in Marlin (`SERIAL_PORT`, `SERIAL_PORT_2` or `SERIAL_PORT_3`), at any usual baud rate.

Coming from ESP3D with the `min_spiffs` partitions? Skip the USB: install `marlink-<your board>-update.bin` from ESP3D's own update page. Marlink keeps your WiFi network.

## Print from Orca Slicer

In the printer's connection settings, choose the host type **OctoPrint** and `marlink.local` as the host. Leave the API key empty. Add [gcode-compress](#smaller-files-with-gcode-compress) for the fastest uploads.

## Home Assistant

Home Assistant finds Marlink by itself, as **OctoPrint**: open Settings > Devices & services and add the discovered device. It asks for a user name, any name will do. Nothing else to install.

<img alt="The printer in Home Assistant during a print" src="docs/home-assistant.png" width="360">

You get the temperatures and controls for them, the state, progress, start and finish time of the print, and buttons to pause, resume and cancel. Home Assistant asks for them every 30 seconds. The buttons to restart or shut down OctoPrint do nothing.

## Update

```sh
curl --data-binary @marlink-btt-esp32u-update.bin http://marlink.local/update
```

## Build it yourself

[`firmware/Configuration.h`](firmware/Configuration.h) has the few options there are: choose the `BOARD`, and the pins come with it. Your own values, such as your WiFi network, can go in `firmware/Configuration_local.h`, which git ignores.

You need [Bun](https://bun.sh) and a C++ compiler. For the ESP32 firmware, also [PlatformIO](https://platformio.org).

```sh
bun install
bun dev              # the web UI with the real core and a pretend printer, no hardware needed
bun run check        # format, lint, types, tests, size of the web UI
bun run build:esp32  # the ESP32 firmware. With "-t upload" it also flashes it over USB
```

| Folder            | What is in it                                                    |
| ----------------- | ---------------------------------------------------------------- |
| `protocol/`       | What the firmware and the web UI say to each other, defined once |
| `web/`            | The web UI (Solid), built into one HTML file inside the firmware |
| `firmware/core/`  | Everything about Marlin, in portable C++                         |
| `firmware/esp32/` | WiFi, web server and serial port of the ESP32                    |
| `firmware/host/`  | The core as a program for your computer                          |
| `dev/`            | The development server and the pretend printer                   |

Read [CONTRIBUTING.md](CONTRIBUTING.md) before you open a pull request.

## License

Copyright (C) 2026 David Buezas

Marlink is free software under the [GNU General Public License](LICENSE), version 3 or any later version, like Marlin.
