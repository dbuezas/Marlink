# Marlink

Firmware that connects a [Marlin](https://marlinfw.org) 3D printer to WiFi, with a small, fast web dashboard. For ESP32 first, ESP8266 and WiFi SD card adapters later.

**Early development: there is no release yet.** What exists so far:

- Finds the printer and its baud rate by itself.
- Dashboard: temperatures, moving the axes and the extruder, print progress, files on the SD card, print / pause / resume / cancel, terminal.
- Uploads from the dashboard and from slicers, with Marlin's binary file transfer: over SPI on boards that have it else over serial. Files packed with [gcode-compress](https://github.com/dbuezas/gcode-compress) work too. On my printer, a 3.66 MB Benchy takes 1.2 s, and 0.4 s packed.
- First start: Marlink opens its own WiFi network, where you enter the name and password of yours.

- Updates over WiFi. A new firmware that crashes or cannot be reached is replaced by the previous one by itself.

Next: uploads to a Marlin without `BINARY_FILE_TRANSFER`.

## Print from Orca Slicer

In the printer's connection settings, choose the host type **OctoPrint** and `marlink.local` as the host. Leave the API key empty.

Marlin needs `BINARY_FILE_TRANSFER` in `Configuration_adv.h`. With `LONG_FILENAME_WRITE_SUPPORT`, files keep their long names.

## Home Assistant

Home Assistant finds Marlink by itself, as **OctoPrint**: open Settings > Devices & services and add the discovered device. It asks for a user name, any name will do. Nothing else to install.

You get the temperatures, the state and progress of the print, its start and finish time, controls for the temperatures, and buttons to pause, resume and cancel. Home Assistant updates them every 30 seconds. The buttons to restart or shut down OctoPrint do nothing.

## Update

```sh
curl --data-binary @firmware/.pio/build/esp32/firmware.bin http://marlink.local/update
```

Marlink can also be installed over WiFi from ESP3D's own update page, and then keeps ESP3D's WiFi network.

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

## License

Copyright (C) 2026 David Buezas

Marlink is free software under the [GNU General Public License](LICENSE), version 3 or any later version, like Marlin.
