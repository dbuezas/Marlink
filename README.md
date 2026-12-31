# Marlink

**WiFi uploads to Marlin through an ESP32: a 3DBenchy in 0.2 seconds.**

Firmware for the ESP32 that connects your [Marlin](https://marlinfw.org) 3D printer to WiFi, with a small dashboard, printing straight from your slicer, and Home Assistant. [How fast yours can be](#how-fast) depends on its connection and its Marlin.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/dashboard-dark.png">
  <img alt="The dashboard: temperatures, controls, files and terminal" src="docs/dashboard-light.png">
</picture>

## Install

You need a printer with Marlin and an SD card, and one of these boards:

| Board                                                                                | Name of its files      | Tested  |
| ------------------------------------------------------------------------------------ | ---------------------- | ------- |
| BIGTREETECH ESP32U, for the WiFi socket of their mainboards                          | `marlink-btt-esp32u`   | Yes     |
| BIGTREETECH ESP32E, the same with the antenna on the module                          | `marlink-btt-esp32e`   | Not yet |
| ESP32 development boards: DevKitC V4, DevKit V1, NodeMCU-32S, Wemos D1 R32 and so on | `marlink-esp32-devkit` | Not yet |

1. Download the `-usb.bin` file of your board from the [releases](https://github.com/dbuezas/Marlink/releases).
2. Connect the board to your computer by USB, **not plugged into the printer**. The BIGTREETECH modules have no USB port: they need a 3.3 V USB to serial adapter on TX, RX and GND, and IO0 connected to GND while they start.
3. Open Espressif's [web flasher](https://espressif.github.io/esptool-js/) in Chrome, connect, and write the file at address `0x0`.
4. Put the module into the printer's WiFi socket, or [wire the development board](#wire-a-development-board).
5. Join the WiFi network **marlink** with your phone. The page opens by itself: choose your network and enter its password. If it does not open, go to <http://192.168.4.1>.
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

## What it does

- **Prints straight from your slicer**, with "Upload and Print". [How to set it up](#print-from-your-slicer).
- **Home Assistant finds it by itself.** It shows up as an OctoPrint, which Home Assistant already supports, so there is no new integration to install.
- **Nothing to set up.** It finds the printer and its baud rate. You only tell it your WiFi.
- **A dashboard with what you need**: temperatures, moving and homing the axes, the heights of the bed, files to print and delete, progress and time left, print speed, pause, resume, cancel, the questions Marlin asks (for example after a filament runout), and a terminal. It says how the last print ended, and why the printer stopped if it did. It is 18 KB, so it opens at once, on the phone too.
- **Hard to break.** It updates over WiFi, and goes back to the previous version by itself if the new one cannot be reached, or crashes 5 times in a row.

## Print from your slicer

In the connection settings of the printer, choose the host type **OctoPrint** (**Octo/Klipper** in OrcaSlicer) and `marlink.local` as the host. Leave the API key empty.

For the fastest uploads, add [gcode-compress](https://github.com/dbuezas/gcode-compress). It needs a Marlin with [the options for it](#good-to-have-in-marlin).

- **OrcaSlicer:** install [its plugin](https://github.com/dbuezas/gcode-compress#orcaslicer-plugin-no-install-needed) and choose it in the process settings, under Others > Slicing Pipeline Plugin.
- **PrusaSlicer, SuperSlicer and Bambu Studio:** run `pipx install gcode-compress`, and enter the full path of the command as a [post-processing script](https://github.com/dbuezas/gcode-compress#use-it-in-a-slicer).

## Home Assistant

Home Assistant finds Marlink by itself, as **OctoPrint**: open Settings > Devices & services and add the discovered device. It asks for a user name, any name will do. Nothing else to install.

<img alt="The printer in Home Assistant during a print" src="docs/home-assistant.png" width="360">

You get the temperatures and controls for them, the state, progress, start and finish time of the print, and buttons to pause, resume and cancel. Home Assistant asks for them every 30 seconds. The buttons to restart or shut down OctoPrint do nothing.

To send G-code from your own automations, add this to `configuration.yaml`, and call `rest_command.printer_gcode` with `gcode: M106 S255`. **It does what you tell it, also during a print**, so think of what moves and heats.

```yaml
rest_command:
  printer_gcode:
    url: http://marlink.local/api/printer/command
    method: post
    content_type: application/json
    payload: '{"command": "{{ gcode }}"}'
```

Several lines at once go as a list: `{"commands": ["G28", "M106 S255"]}`. It is the [same as in OctoPrint](https://docs.octoprint.org/en/main/api/printer.html#send-an-arbitrary-command-to-the-printer), so other programs can use it too. The answer only says that Marlink took the lines, not what Marlin replied.

## Only for a network you trust

Marlink has no password. Everybody on your network can use it: move and heat the printer, start and cancel prints, upload and delete files, install another firmware, and connect it to another WiFi. On a [WiFi SD card](#wifi-sd-cards-experimental) they can read, change and delete all files on it. It only refuses uploads and commands that other web sites send through your browser.

So never make it reachable from the internet, for example with a port forwarded in your router. To use it from outside, connect to your home with a VPN. To see the temperatures, and to pause or cancel a print, Home Assistant is enough. In an office or a makerspace, put it on a separate network, together with the computers that may use it.

## How fast

A 3DBenchy, 3.6 MB of G-code, from the computer to the SD card, measured on my printer (BTT SKR 3, ESP32U module):

|                                                          |       Time |         Speed |                 |
| -------------------------------------------------------- | ---------: | ------------: | --------------: |
| G-code as text, serial at 1 Mbaud, the maximum of Marlin |       64 s |     0.06 MB/s |                 |
| Binary, serial at 1 Mbaud                                |       50 s |     0.07 MB/s |     1.3x faster |
| Binary, serial at 8 Mbaud \*                             |      4.7 s |      0.8 MB/s |      14x faster |
| Binary, SPI \*                                           |     0.82 s |      4.4 MB/s |      75x faster |
| + G-code delta \*                                        |     0.22 s |     16.8 MB/s |     300x faster |
| + heatshrink \*                                          | **0.19 s** | **19.6 MB/s** | **350x faster** |

The speed counts the G-code as it was before the compression. The time does not include the compression on the computer. The lines with SPI are the medians of 10 to 56 uploads, with the version after Marlink 0.4.1, gcode-compress 0.4 and my newest changes to Marlin. The serial ones are from an earlier version.

\* With my changes to Marlin, [on their way](#pending) into the official one. SPI needs the SPI pins of the WiFi module connected to the mainboard, as they are on the BTT SKR 3.

G-code delta comes from [gcode-compress](https://github.com/dbuezas/gcode-compress), which makes the G-code 5 to 8 times smaller, right in your slicer. Heatshrink is an optional second step: a little smaller, for 8 KB of RAM in Marlin. Marlink uses the fastest way your printer offers, by itself.

What the limit is:

- **Over serial, the baud rate.** Set the highest one that works on your printer, and compress: it saves the most there.
- **Over SPI without compression, the WiFi:** about 4.5 MB/s here.
- **Over SPI with G-code delta, the SD card.** Without writing to it, the same upload is over a third faster.

A big file shows the speed without the start and the end, which count more in a short upload. 50 MB of G-code, over SPI:

|                                       |      Time |         Speed |
| ------------------------------------- | --------: | ------------: |
| Without compression                   |    10.7 s |      4.6 MB/s |
| G-code delta                          |     2.6 s |     19.2 MB/s |
| G-code delta + heatshrink             | **2.5 s** | **20.0 MB/s** |
| The same, without writing to the card |     1.5 s |     32.2 MB/s |

## ESP8266 modules (experimental)

The small and cheap WiFi modules, such as the ESP-01S, ESP-07 and ESP-12, can do almost the same as the ESP32: the dashboard, printing from your slicer, and Home Assistant. They need 1 MB of flash.

**I have not tested it on a real printer yet**, only with a pretend one on the serial port of an ESP8266. What is different:

- Uploads go over serial only: 2 MB took 22 s at 1 Mbaud (0.09 MB/s), and 700 KB took 28 s at 250000 baud (0.025 MB/s).
- It lists up to 64 files.
- Files made smaller by [gcode-compress](https://github.com/dbuezas/gcode-compress) work too, with the same [options in Marlin](#good-to-have-in-marlin): Marlin unpacks them, not the module.
- It cannot go back to the previous version by itself after a bad update.

Write `marlink-esp8266-module.bin` at address `0x0`, with a 3.3 V USB to serial adapter on TX, RX and GND, and GPIO0 connected to GND while the module starts. Then go on with step 4 of the [installation](#install). The same file is for [updates](#update).

## WiFi SD cards (experimental)

Marlink also runs on the BIGTREETECH TF Cloud V1.0, an ESP8266 with an SD card that goes into the printer's SD slot. Upload from the dashboard, from your slicer, or open the card as a network drive at `http://marlink-sd.local/sd` (macOS, Windows and Linux).

It has no connection to Marlin, so it only handles files: no temperatures, no controls, and you start the print at the printer. I have not tested it inside a printer yet.

| 3DBenchy, 3.66 MB           |  Time |    Speed |
| --------------------------- | ----: | -------: |
| Upload                      |   3 s | 1.2 MB/s |
| Copy to the network drive   | 3.6 s | 1.0 MB/s |
| Read from the network drive | 4.1 s | 0.9 MB/s |

Measured with a WiFi signal of -70 dBm. Small files take about 0.6 s each on macOS, which asks the card some 28 things about every one of them, 0.3 s on Windows and 0.15 s on Linux. The WiFi is the limit, not the SD card. It takes only plain G-code, so turn gcode-compress off.

Flash it over USB, outside of the printer: hold BOOT, press and release RST, then release BOOT, and write `marlink-btt-tf-cloud.bin` at address `0x0`. Unplug it and plug it in again, join the WiFi network **marlink-sd**, and choose your own network on the page that opens. The same file is for [updates](#update), at `http://marlink-sd.local/update`. It cannot go back to the previous version by itself after a bad one.

## Good to have in Marlin

None of it is required. In `Configuration_adv.h`:

| Option                                                      | What it is good for                                                                                                        |
| ----------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------- |
| `BINARY_FILE_TRANSFER`                                      | Faster uploads, and files arrive complete. Without it, only G-code can be uploaded, without its comments and preview image |
| `EMERGENCY_PARSER`                                          | Cancel a print while it heats, and resume one with its head parked                                                         |
| `HOST_ACTION_COMMANDS`, `HOST_PROMPT_SUPPORT`               | Shows when the printer pauses by itself, and what it asks                                                                  |
| `AUTO_REPORT_TEMPERATURES`                                  | Temperatures stay live during long commands, such as homing and leveling                                                   |
| `SET_PROGRESS_MANUALLY`, `SET_REMAINING_TIME`, `M73_REPORT` | The time left comes from the slicer, if it writes `M73` into the file. Without it, Marlink estimates                       |
| `LONG_FILENAME_HOST_SUPPORT`, `LONG_FILENAME_WRITE_SUPPORT` | Files keep their long names                                                                                                |

With [my changes to Marlin](#pending), also these. The values are the ones of my printer, a board with less RAM needs smaller ones:

| Option                                          | What it is good for                                                              |
| ----------------------------------------------- | -------------------------------------------------------------------------------- |
| `BINARY_FILE_TRANSFER_SPI`                      | Uploads over SPI, the fastest way. Needs the pins connected, as on the BTT SKR 3 |
| `BINARY_FILE_TRANSFER_SPI_READY_PIN`            | The pin that tells Marlink that SPI is ready. Already set for the BTT SKR 3      |
| `BINARY_FILE_TRANSFER_PACKET_SIZE 4096`         | Bigger packets, so less waiting for answers                                      |
| `BINARY_FILE_TRANSFER_SD_BUFFER_SIZE 32768`     | Bigger writes, which the SD card takes much faster                               |
| `BINARY_FILE_TRANSFER_GCODE_DELTA`              | Takes G-code delta from gcode-compress 0.4 or later. Needs 1.5 KB of RAM         |
| `BINARY_FILE_TRANSFER_HEATSHRINK_WINDOW 13`     | Takes heatshrink from gcode-compress, if you turn it on. Needs 8 KB of RAM       |
| `RX_BUFFER_SIZE 2048`, `SERIAL_RX_DMA_AT_START` | No lost bytes at high baud rates                                                 |
| `SDIO_CLOCK 50000000`                           | Twice the clock for the SD card on an STM32H7. Needs a card that can             |
| `D_CACHE_FLASH_ONLY` (a build flag)             | The data cache of an STM32H7, only for reads from flash: less work for Marlin    |

And in `Configuration.h`, the highest `BAUDRATE` that works: 1000000 with the official Marlin, up to 8000000 with my changes.

## Update

In the dashboard, under **Update**: it looks for a new version and installs it, or takes a file that you choose. Or with the `-update.bin` file of your board, from a terminal:

```sh
curl --data-binary @marlink-btt-esp32u-update.bin http://marlink.local/update
```

If an ESP32 restarted by itself, or went back to the previous version, `http://marlink.local/before` shows why, and the last lines between Marlink and the printer. It forgets them without power. `http://marlink.local/device` tells the board, how long it has been running, and how much memory is free.

## Build it yourself

[`firmware/Configuration.h`](firmware/Configuration.h) has the few options there are: choose the `BOARD`, and the pins come with it. Your own values, such as your WiFi network, can go in `firmware/Configuration_local.h`, which git ignores.

You need [Bun](https://bun.sh) and a C++ compiler. For the firmware, also [PlatformIO](https://platformio.org).

```sh
bun install
bun dev              # the web UI with the real core and a pretend printer, no hardware needed
bun run check        # format, lint, types, tests, size of the web UI
bun run build:esp32  # the ESP32 firmware. With "-t upload" it also flashes it over USB
bun run build:esp8266  # the firmware for ESP8266 modules, and the one for WiFi SD cards
```

| Folder              | What is in it                                                                 |
| ------------------- | ----------------------------------------------------------------------------- |
| `protocol/`         | What the firmware and the web UI say to each other, defined once              |
| `web/`              | The web UI (Solid), built into one HTML file inside the firmware              |
| `firmware/core/`    | Everything about Marlin, in portable C++                                      |
| `firmware/esp32/`   | WiFi, web server and serial port of the ESP32                                 |
| `firmware/esp8266/` | The same for the ESP8266, with `module/` and `sd-card/` for what is different |
| `firmware/host/`    | The core as a program for your computer                                       |
| `dev/`              | The development server and the pretend printer                                |

Read [CONTRIBUTING.md](CONTRIBUTING.md) before you open a pull request.

## Pending

- **ESP8266 modules** and the **TF Cloud** in a real printer: tell me if you try one.
- **More WiFi SD cards**, such as the FYSETC SD-WIFI.
- **My changes to Marlin.** Big packets and G-code delta are in [#29171](https://github.com/MarlinFirmware/Marlin/pull/29171), and high baud rates in [#29167](https://github.com/MarlinFirmware/Marlin/pull/29167), both waiting to be merged. So are the faster SD card ([#29168](https://github.com/MarlinFirmware/Marlin/pull/29168)) and the data cache ([#29169](https://github.com/MarlinFirmware/Marlin/pull/29169)) of the STM32H7. The pull request for SPI comes after them.
- **More mainboards.** SPI and the highest baud rates work on the STM32H7 for now. Other chips can do it too, that part is not written yet.

## License

Copyright (C) 2026 David Buezas

Marlink is free software under the [GNU General Public License](LICENSE), version 3 or any later version, like Marlin.
