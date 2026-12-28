# Changelog

## 0.1.1

- Fixed: an upload that Marlin refused could delete another file from the SD card. Please update.
- Fixed: files with `+`, `=` or `,` in their name did not arrive.

## 0.1.0

The first version, for the ESP32.

- Uploads to the printer's SD card from the dashboard and from Orca Slicer, over SPI, serial with the binary file transfer, or plain serial with any Marlin.
- Takes files compressed with [gcode-compress](https://github.com/dbuezas/gcode-compress).
- Dashboard with temperatures, controls to move and home the axes and to move the extruder, files, print progress, time left and speed, pause, resume, cancel and a terminal.
- Finds the baud rate of the printer and remembers it. The Settings can fix one.
- Home Assistant finds it as OctoPrint.
- Updates over WiFi, with the previous version as a safety net.
