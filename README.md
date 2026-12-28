# Marlink

Firmware that connects a [Marlin](https://marlinfw.org) 3D printer to WiFi, with a small, fast web dashboard. For ESP32 first, ESP8266 and WiFi SD card adapters later.

**Early development: there is no release yet.** What exists so far:

- Finds the printer and its baud rate by itself.
- Dashboard: temperatures, print progress, files on the SD card, print / pause / resume / cancel, terminal.
- First start: Marlink opens its own WiFi network, where you enter the name and password of yours.

Next: fast uploads to the printer's SD card, printing directly from Orca Slicer, Home Assistant, updates over WiFi.

## Choose your board

Set `BOARD` in [`firmware/Configuration.h`](firmware/Configuration.h) to one of [`firmware/boards.h`](firmware/boards.h). The pins come with it.

ESP3D's documentation explains [how to wire and flash many boards](https://esp3d.io/esp3d/version-21x/hardware/). The wiring is the same for Marlink.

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
