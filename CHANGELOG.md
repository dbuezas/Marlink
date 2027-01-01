# Changelog

## 0.5.2

- An emergency stop goes out at once, also while an upload waits.
- An upload ends at once when the printer restarts. Before, the rest of the file could reach it as G-code.
- Fixed: an upload whose last write failed left an unfinished file.
- Fixed: noise on the serial port could break the list of files.
- ESP32: no update while an upload runs.
- The WiFi network can only be set during the first setup.
- The dashboard notices when the board has lost its power.
- WiFi SD cards: renaming, replacing and deleting files is safe when the power goes away, also with letters such as ü. They say when the printer is using the card.

## 0.5.1

- For gcode-compress 0.5, which makes files a third smaller than before. It needs my newest changes to Marlin.
- Fixed: after a refused upload, the reason was sometimes a message of Marlin that had nothing to do with it.
- Files packed with heatshrink go to Marlin the way the official one expects them.

## 0.5.0

- ESP32: uploads from slicers are about 25% faster. On my printer, 12 MB of G-code went from 3.8 s to 2.9 s, and from 0.98 s to 0.75 s with the G-code delta.
- ESP32: files that are not compressed upload another 7% faster, because the module answers the computer with fewer packets. A lost packet no longer makes the computer repeat the ones after it.
- Fixed: a compressed file that Marlin cannot unpack arrived on the SD card as garbage, and counted as uploaded. Now it is refused.

## 0.4.1

- An update is confirmed within seconds, as soon as the dashboard reaches it. Before, turning the printer off during the first minute brought the previous version back.
- ESP32: a new version that keeps crashing goes back to the previous one by itself, after 5 crashes in a row.
- Fixed: deleting several files quickly deleted only the last one.

## 0.4.0

- Uploads no longer stall when the WiFi loses packets. On my printer the slowest of many 4 MB uploads went from 15 s to 1.3 s. They also survive 15 s without data.
- The dashboard updates Marlink with one click, or with a file that you choose. This works from this version on, so please install this one by hand.
- The dashboard shows Marlin's questions with their buttons, the heights of the bed, why the printer stopped, and how the last print ended. It can also delete files from the SD card.
- The time left comes from the slicer when Marlin reports it, and temperatures stay live during long commands.
- Home Assistant can send G-code.
- Fixed: "Upload and print" from Cura only uploaded.
- Fixed: without the binary file transfer, files that are not G-code arrived damaged. Now they are refused.
- Fixed: every upload lost a little memory on the ESP32 until the next restart.
- ESP32: 16 KB more free RAM. After a restart, `/before` tells why it happened and shows the last lines before it.
- ESP8266, not tested on a real one yet: many files on the SD card no longer use up the RAM, and uploads wait for the first setup.

## 0.3.1

- WiFi SD cards: reading is about 20% faster, and copying many small files from a Mac to the network drive takes about 40% less time.
- WiFi SD cards: the network drive is tested on Windows 11 and Linux too, not only on macOS.
- ESP8266: connections stay open for the next request.

## 0.3.0

- The first setup opens by itself on your phone, and lists the WiFi networks in reach with their signal. With a wrong password it asks again.
- New, experimental: a version for ESP8266 modules such as the ESP-01S, with the dashboard, printing from the slicer and Home Assistant. I have tested it only with a pretend printer.
- The version for WiFi SD cards (BIGTREETECH TF Cloud V1.0) is now ready to download, also experimental: I have not tested it inside a printer yet. It has more free RAM, does not restart any more when several dashboards are open, and opens at once from a Mac.
- The list of files takes less RAM.

## 0.2.0

- The dashboard takes several files at once and whole folders, and says why an upload failed.
- New: a version for WiFi SD cards, for the BIGTREETECH TF Cloud V1.0 (ESP8266). You have to build it yourself for now, and I have not tested it inside a printer yet.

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
