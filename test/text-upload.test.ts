import { expect, test } from "bun:test";
import { setUp, upload } from "./printer.ts";

const bytes = (text: string) => new TextEncoder().encode(text);
const lines = Array.from({ length: 1500 }, (_, i) => `G1 X${(i / 7).toFixed(3)} Y${i % 200} E${i}`);
const saved = (kept: string[]) => kept.map((line) => `${line}\r\n`).join("");

/** A printer as it comes from the factory: no binary transfer, short names, a small receive buffer. */
function plainMarlin() {
  const t = setUp();
  t.printer.marlin.binaryTransfer = false;
  t.printer.marlin.rxBuffer = 128;
  const onCard = (name: string) => {
    const content = t.printer.marlin.contents.get(name);
    return content && new TextDecoder().decode(content);
  };
  return { ...t, onCard };
}

test("uploads to a Marlin without binary transfer, and never fills its buffer", async () => {
  const t = plainMarlin();
  expect(await upload(t, "part.gcode", bytes(lines.join("\n")))).toBe("");
  expect(t.onCard("part.gcode")).toBe(saved(lines));
  expect(t.printer.marlin.mostWaiting).toBeWithin(100, 128);
});

test("leaves out comments, empty lines and what would end the file", async () => {
  const t = plainMarlin();
  const file = "; made by a slicer\r\n\r\n  G28 ; home\r\nM117 M29\nM290 Z0.1\n;\nM29\nG1 X1";
  expect(await upload(t, "odd.gcode", bytes(file))).toBe("");
  expect(t.onCard("odd.gcode")).toBe(saved(["G28", "M290 Z0.1", "G1 X1"]));
});

test("survives lost and damaged lines", async () => {
  const t = plainMarlin();
  let count = 0;
  t.printer.marlin.disturbText = (text) => {
    count++;
    if (count % 97 === 0) return "";
    return count % 31 === 0 ? text.replace(/[0-9]/, "x") : text;
  };
  expect(await upload(t, "rough.gcode", bytes(lines.slice(0, 400).join("\n")))).toBe("");
  expect(t.onCard("rough.gcode")).toBe(saved(lines.slice(0, 400)));
});

test("does not send the file when Marlin cannot open it", async () => {
  const t = plainMarlin();
  t.printer.marlin.disk = "broken";
  expect(await upload(t, "part.gcode", bytes("G1 X1"))).toContain("cannot open");
  expect(t.seen.sent.filter((line) => line.includes("G1 X1"))).toEqual([]);
  expect(t.seen.sent.filter((line) => line.includes("M30"))).toEqual([]);
});

test("a cancelled text upload leaves no file, and the printer usable", async () => {
  const t = plainMarlin();
  await t.until(() => t.seen.files);
  let result: string | undefined;
  void t.core.upload("half.gcode", bytes(lines.join("\n"))).then((error) => (result = error));
  await t.until(() => (t.seen.state?.job.done ?? 0) > 5000);
  t.core.client("cancel");
  await t.until(() => result !== undefined);
  expect(result).toBe("Cancelled");
  expect(t.onCard("half.gcode")).toBeUndefined();
  expect(await upload(t, "whole.gcode", bytes(lines.slice(0, 50).join("\n")))).toBe("");
  expect(t.onCard("whole.gcode")).toBe(saved(lines.slice(0, 50)));
});

test("refuses packed files, which only the binary transfer can unpack", async () => {
  const t = plainMarlin();
  await t.until(() => t.seen.files);
  expect(await t.core.upload("a.gcode", bytes("\0GCD\x0f\0\x01data"))).toContain("packed");
});

test("refuses what is not G-code, which would arrive damaged", async () => {
  const t = plainMarlin();
  await t.until(() => t.seen.files);
  for (const name of ["firmware.bin", "part.gcode.gz", "part.bgcode", "gcode"])
    expect(await t.core.upload(name, bytes("G28"))).toContain("BINARY_FILE_TRANSFER");
  expect(t.seen.sent.filter((line) => line.includes("M28"))).toEqual([]);
  for (const name of ["PART.GCO", "part.g"]) {
    expect(await upload(t, name, bytes("G28"))).toBe("");
    expect(t.onCard(name)).toBe(saved(["G28"]));
  }
});

test("takes other files with the binary transfer", async () => {
  const t = setUp();
  const data = Uint8Array.from({ length: 3000 }, (_, i) => i & 0xff);
  expect(await upload(t, "other.bin", data)).toBe("");
  expect(t.printer.marlin.contents.get("other.bin")).toEqual(data);
});
