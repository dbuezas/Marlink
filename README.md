# Marlink

Firmware that connects a [Marlin](https://marlinfw.org) 3D printer to WiFi, with a small, fast web dashboard. For ESP32 first, ESP8266 and WiFi SD card adapters later.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/dashboard-dark.png">
  <img alt="The dashboard: temperatures, controls, files and terminal" src="docs/dashboard-light.png">
</picture>

**Early development: there is no release yet, and it is tested only on my printer.** What it does:

- Finds the printer and its baud rate by itself.
- Dashboard: temperatures, moving the axes and the extruder, print progress, files on the SD card, print / pause / resume / cancel, terminal. Light or dark like your system.
- Fast uploads from the dashboard and from slicers. On my printer, a 3.66 MB Benchy takes 1.2 s, and 0.4 s packed with [gcode-compress](https://github.com/dbuezas/gcode-compress).
- Prints from Orca Slicer, and works with Home Assistant, with nothing else to install.
- Updates over WiFi. A new firmware that crashes or cannot be reached is replaced by the previous one by itself.

## What you need

- A printer with Marlin and an SD card in it. Enable `BINARY_FILE_TRANSFER` in `Configuration_adv.h` for the fastest uploads, and `EMERGENCY_PARSER` so that a print can be cancelled while it heats. With `LONG_FILENAME_WRITE_SUPPORT`, files keep their long names. Without `BINARY_FILE_TRANSFER` uploads work too, only slower. Then the comments of the file are left out, and with them the preview image.
- One of these boards:

| `BOARD`              | Board                                                                                | Uploads       | Tested |
| -------------------- | ------------------------------------------------------------------------------------ | ------------- | ------ |
| `BOARD_BTT_ESP32U`   | BIGTREETECH ESP32U, for the WiFi socket of their mainboards                          | SPI or serial | SPI    |
| `BOARD_BTT_ESP32E`   | BIGTREETECH ESP32E, the same with the antenna on the module                          | SPI or serial | No     |
| `BOARD_ESP32_DEVKIT` | ESP32 development boards: DevKitC V4, DevKit V1, NodeMCU-32S, Wemos D1 R32 and so on | Serial        | No     |

SPI is what makes uploads this fast. It needs a mainboard with an STM32H7, such as the SKR 3, and a Marlin with `BINARY_FILE_TRANSFER_SPI`, which is not in the official Marlin yet. Without it, Marlink uploads over serial by itself, and the baud rate is the limit.

## Install

1. Install [Bun](https://bun.sh) and [PlatformIO](https://platformio.org), then get Marlink's dependencies with `bun install`.
2. Set `BOARD` in [`firmware/Configuration.h`](firmware/Configuration.h). The pins come with it.
3. Connect the board to your computer by USB, **not plugged into the printer**. The BIGTREETECH modules have no USB port: they need a 3.3 V USB to serial adapter on TX, RX and GND, and IO0 connected to GND while they start.
4. Build and flash:

   ```sh
   bun run build:esp32 -t upload
   ```

5. Put the board into the printer. For a development board, connect GND to GND, its TX to the RX of a free serial port of the mainboard, and its RX to the TX. Power it from the mainboard's 5 V on its 5V (VIN) pin, never from there and USB at the same time. The ESP32's other pins only stand 3.3 V. ESP3D's documentation shows [the pinout of many boards](https://esp3d.io/esp3d/version-3x/hardware/), and the wiring is the same for Marlink.
6. Marlink opens a WiFi network called **marlink**. Join it, open <http://192.168.4.1>, and enter the name and password of your own network.
7. Open <http://marlink.local>.

In Marlin, the serial port that Marlink is on must be enabled (`SERIAL_PORT`, `SERIAL_PORT_2` or `SERIAL_PORT_3`). Any usual baud rate works, faster is better.

If the board already runs ESP3D with the `min_spiffs` partitions, you can skip the USB: install `firmware/.pio/build/esp32/firmware.bin` from ESP3D's own update page. Marlink then keeps ESP3D's WiFi network.

## Print from Orca Slicer

In the printer's connection settings, choose the host type **OctoPrint** and `marlink.local` as the host. Leave the API key empty.

## Home Assistant

Home Assistant finds Marlink by itself, as **OctoPrint**: open Settings > Devices & services and add the discovered device. It asks for a user name, any name will do. Nothing else to install.

You get the temperatures, the state and progress of the print, its start and finish time, controls for the temperatures, and buttons to pause, resume and cancel. Home Assistant updates them every 30 seconds. The buttons to restart or shut down OctoPrint do nothing.

## Update

```sh
bun run build:esp32
curl --data-binary @firmware/.pio/build/esp32/firmware.bin http://marlink.local/update
```

## Configuration

[`firmware/Configuration.h`](firmware/Configuration.h) has the few options there are. Your own values, such as your WiFi network, can go in `firmware/Configuration_local.h`, which git ignores.

## Develop

You need [Bun](https://bun.sh) and a C++ compiler. For the ESP32 firmware, also [PlatformIO](https://platformio.org).

```sh
bun install
bun dev              # the web UI with the real core and a pretend printer, no hardware needed
bun run check        # format, lint, types, tests, size of the web UI
bun run build:esp32  # the ESP32 firmware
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
