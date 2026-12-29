// Builds the firmware of every board into release/. For the ESP32 one file for updates over WiFi, and one for a new board over
// USB. For the ESP8266 the same file does both.
import { mkdir, readFile } from "node:fs/promises";
import { $ } from "bun";

const root = `${import.meta.dir}/..`;
const built = `${root}/firmware/.pio/build/esp32`;
if (await Bun.file(`${root}/firmware/Configuration_local.h`).exists())
  throw new Error(
    "Configuration_local.h may hold a WiFi password: never release a firmware built with it",
  );

const boards = (await readFile(`${root}/firmware/boards.h`, "utf8")).matchAll(
  /^#define BOARD_(\w+)/gm,
);
await mkdir(`${root}/release`, { recursive: true });
for (const [, board] of boards) {
  const name = `${root}/release/marlink-${board!.toLowerCase().replaceAll("_", "-")}`;
  await $`bun run build:esp32`
    .cwd(root)
    .env({ ...process.env, PLATFORMIO_BUILD_FLAGS: `-DBOARD=BOARD_${board}` });
  await Bun.write(`${name}-update.bin`, Bun.file(`${built}/firmware.bin`));

  // The parts of the flash at their addresses, see partitions.csv. 0xff is empty flash.
  const parts = {
    bootloader: 0x1000,
    partitions: 0x8000,
    ota_data_initial: 0xe000,
    firmware: 0x10000,
  };
  const files = await Promise.all(
    Object.entries(parts).map(async ([file, at]) => ({
      at,
      data: await Bun.file(`${built}/${file}.bin`).bytes(),
    })),
  );
  const image = new Uint8Array(Math.max(...files.map(({ at, data }) => at + data.length))).fill(
    0xff,
  );
  for (const { at, data } of files) image.set(data, at);
  await Bun.write(`${name}-usb.bin`, image);
}

await $`bun run build:esp8266`.cwd(root);
for (const [environment, name] of [
  ["esp8266-module", "marlink-esp8266-module"],
  ["esp8266-sd-card", "marlink-btt-tf-cloud"],
])
  await Bun.write(
    `${root}/release/${name}.bin`,
    Bun.file(`${root}/firmware/.pio/build/${environment}/firmware.bin`),
  );
