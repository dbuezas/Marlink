# Changelog

## 0.1.0

The first version, for the ESP32.

- Uploads to the printer's SD card from the dashboard and from Orca Slicer, over SPI, serial with the binary file transfer, or plain serial with any Marlin.
- Takes files compressed with [gcode-compress](https://github.com/dbuezas/gcode-compress).
- Dashboard with temperatures, controls to move the axes and the extruder, files, print progress and time left, pause, resume, cancel and a terminal.
- Home Assistant finds it as OctoPrint.
- Updates over WiFi, with the previous version as a safety net.
