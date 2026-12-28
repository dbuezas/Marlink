# Marlink

Firmware that connects a [Marlin](https://marlinfw.org) 3D printer to WiFi, with a small, fast web dashboard. For ESP32 first, ESP8266 and WiFi SD card adapters later.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/dashboard-dark.png">
  <img alt="The dashboard: temperatures, controls, files and terminal" src="docs/dashboard-light.png">
</picture>

- **Uploads in a second.** A 3.66 MB Benchy takes 1.4 s to the SD card of my printer, or 0.5 s when compressed with [gcode-compress](https://github.com/dbuezas/gcode-compress). [What yours can do](#how-fast) depends on its connection and its Marlin.
- **Prints straight from Orca Slicer**, with "Upload and Print".
- **Home Assistant finds it by itself.** Nothing to install there.
- **Nothing to set up.** It finds the printer and its baud rate. You only tell it your WiFi.
- **A dashboard with what you need**: temperatures, moving the axes, files, progress and time left, pause, resume, cancel, and a terminal. It is 13 KB, so it opens at once, on the phone too.
- **Hard to break.** It updates over WiFi, and goes back to the previous version by itself if the new one crashes or cannot be reached.

## How fast

3DBenchy, 3.66 MB of G-code, from the computer to the SD card, measured on my printer (BTT SKR 3, ESP32U module):

|                                                          |       Time |                 |
| -------------------------------------------------------- | ---------: | --------------: |
| G-code as text, serial at 1 Mbaud, the maximum of Marlin |       64 s |                 |
| Binary, serial at 1 Mbaud                                |       50 s |     1.3x faster |
| Binary, serial at 8 Mbaud \*                             |      4.7 s |      14x faster |
| + G-code delta \*                                        |      1.3 s |      48x faster |
| + deflate instead of delta \*                            |      1.3 s |      48x faster |
| + delta and deflate \*                                   |     0.85 s |      75x faster |
| + SPI instead of serial \*                               | **0.48 s** | **130x faster** |

\* With my changes to Marlin, which are not merged yet: [#29171](https://github.com/MarlinFirmware/Marlin/pull/29171) and [#29167](https://github.com/MarlinFirmware/Marlin/pull/29167). Pull requests for deflate and SPI come after them. SPI needs a mainboard with an STM32H7.

Delta and deflate are the two steps of [gcode-compress](#smaller-files-with-gcode-compress). Marlink uses the fastest way your printer offers, by itself. Over serial the baud rate is the limit, so set the highest one that works on your printer.

### Smaller files with gcode-compress

[gcode-compress](https://github.com/dbuezas/gcode-compress) is my companion tool that compresses the G-code in the slicer. Marlin unpacks it while it writes, so the file on the SD card is the original, byte for byte.

| 3DBenchy                         |    Size |              |
| -------------------------------- | ------: | -----------: |
| G-code                           | 3663 KB |              |
| G-code delta                     |  984 KB | 3.7x smaller |
| Deflate                          |  977 KB | 3.7x smaller |
| G-code delta + deflate (default) |  594 KB | 6.2x smaller |

Compressing it takes about 0.05 s on a MacBook Air M5. Install it with `pipx install gcode-compress` and set it as post-processing script in OrcaSlicer, PrusaSlicer or Bambu Studio, or use [its OrcaSlicer plugin](https://github.com/dbuezas/gcode-compress#orcaslicer-plugin-no-install-needed). The printer needs a Marlin with [my changes](#how-fast), which unpack it.

## What you need

A printer with Marlin and an SD card, and one of these boards:

| Board                                                                                | Name of its files      | Tested  |
| ------------------------------------------------------------------------------------ | ---------------------- | ------- |
| BIGTREETECH ESP32U, for the WiFi socket of their mainboards                          | `marlink-btt-esp32u`   | Yes     |
| BIGTREETECH ESP32E, the same with the antenna on the module                          | `marlink-btt-esp32e`   | Not yet |
| ESP32 development boards: DevKitC V4, DevKit V1, NodeMCU-32S, Wemos D1 R32 and so on | `marlink-esp32-devkit` | Not yet |

Good to have in Marlin's `Configuration_adv.h`, none of it is required:

- `BINARY_FILE_TRANSFER`: faster uploads, and files arrive complete. Without it, comments are left out, and the preview image with them.
- `EMERGENCY_PARSER`: cancel a print while it heats, and resume one with its head parked.
- `LONG_FILENAME_HOST_SUPPORT` and `LONG_FILENAME_WRITE_SUPPORT`: files keep their long names.

## Install

1. Download the `-usb.bin` file of your board from the [releases](https://github.com/dbuezas/Marlink/releases).
2. Connect the board to your computer by USB, **not plugged into the printer**. The BIGTREETECH modules have no USB port: they need a 3.3 V USB to serial adapter on TX, RX and GND, and IO0 connected to GND while they start.
3. Open Espressif's [web flasher](https://espressif.github.io/esptool-js/) in Chrome, connect, and write the file at address `0x0`.
4. Put the module into the printer's WiFi socket, or [wire the development board](#wire-a-development-board).
5. Join the WiFi network **marlink**, open <http://192.168.4.1>, and enter the name and password of your own network.
6. Open <http://marlink.local>.

The serial port must be enabled in Marlin (`SERIAL_PORT`, `SERIAL_PORT_2` or `SERIAL_PORT_3`). Marlink finds its baud rate and remembers it. You can also choose one in the Settings of the dashboard.

Coming from ESP3D with the `min_spiffs` partitions? Skip the USB: install your board's `-update.bin` from ESP3D's own update page. Marlink keeps your WiFi network.

### Wire a development board

| Development board | Mainboard                |
| ----------------- | ------------------------ |
| GND               | GND                      |
| TX                | RX of a free serial port |
| RX                | TX of the same port      |
| 5V (VIN)          | 5 V                      |

Never power it from the mainboard and USB at the same time. The pins of the ESP32 only stand 3.3 V, so do not connect them to a 5 V serial port directly. ESP3D's documentation shows [where the pins are on many mainboards](https://esp3d.io/esp3d/version-3x/hardware/).

## Print from Orca Slicer

In the printer's connection settings, choose the host type **OctoPrint** and `marlink.local` as the host. Leave the API key empty. Add [gcode-compress](#smaller-files-with-gcode-compress) for the fastest uploads.

## Home Assistant

Home Assistant finds Marlink by itself, as **OctoPrint**: open Settings > Devices & services and add the discovered device. It asks for a user name, any name will do. Nothing else to install.

<img alt="The printer in Home Assistant during a print" src="docs/home-assistant.png" width="360">

You get the temperatures and controls for them, the state, progress, start and finish time of the print, and buttons to pause, resume and cancel. Home Assistant asks for them every 30 seconds. The buttons to restart or shut down OctoPrint do nothing.

## Update

With the `-update.bin` file of your board, over WiFi:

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
