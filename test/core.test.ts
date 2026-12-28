import { afterEach, expect, test } from "bun:test";
import { startCore } from "../dev/core.ts";
import { FakeMarlin } from "../dev/fake-marlin.ts";
import type { Message, PrinterFile, State } from "../protocol/protocol.ts";

let running: ReturnType<typeof startCore> | undefined;
afterEach(() => running?.stop());

/** The core with a pretend printer and a clock that only moves when told to. */
function setUp({ on = true, setup = false } = {}) {
  const seen = {
    state: undefined as State | undefined,
    files: undefined as PrinterFile[] | undefined,
    log: [] as string[],
    sent: [] as string[],
    baudChanges: 0,
    wifi: undefined as [string, string] | undefined,
  };
  const printer = {
    on,
    marlin: new FakeMarlin((text) => c.serial(text)),
  };
  const c = startCore(
    {
      serial(data) {
        seen.sent.push(data.trim());
        if (printer.on) printer.marlin.receive(data);
      },
      broadcast(json) {
        const message = JSON.parse(json) as Message;
        if ("state" in message) seen.state = message.state;
        else if ("files" in message) seen.files = message.files;
        else seen.log.push(message.log);
      },
      packet: (data) => printer.on && printer.marlin.packet(data),
      nextBaudRate: () => seen.baudChanges++,
      wifi: (...settings) => (seen.wifi = settings),
    },
    { setup },
  );
  running = c;
  let now = 0;
  /** Let time pass until the condition holds. */
  async function until(condition: () => unknown, limitSeconds = 60) {
    const end = now + limitSeconds * 1000;
    while (!condition()) {
      if (now > end) throw new Error(`Not within ${limitSeconds} s: ${condition}`);
      now += 100;
      if (printer.on) printer.marlin.advance(0.1);
      c.tick(now);
      await Bun.sleep(1);
    }
  }
  return { core: c, seen, printer, until };
}

const job = (seen: { state?: State }) => seen.state?.job.status;

test("finds the printer and shows what it is", async () => {
  const { seen, until } = setUp();
  await until(() => seen.state?.heaters.length && seen.files);
  expect(seen.state).toMatchObject({
    connected: true,
    machine: "Fake Printer",
    firmware: "Marlin 2.1.3 (Dec 28 2026 10:00:00)",
    job: { status: "none" },
  });
  expect(seen.state?.heaters.map((h) => h.id)).toEqual(["T", "B"]);
  expect(seen.files).toEqual(new FakeMarlin(() => {}).files);
});

test("does not show its own polling in the terminal", async () => {
  const { core, seen, until } = setUp();
  await until(() => seen.files);
  expect(seen.log).toEqual([]);
  core.client("gcode M23 NOPE.GCO");
  await until(() => seen.log.length >= 3);
  expect(seen.log).toEqual(["> M23 NOPE.GCO", "< open failed, File: NOPE.GCO.", "< ok"]);
});

test("shows Marlin's reports in the terminal only when somebody asked", async () => {
  const { core, seen, printer, until } = setUp();
  await until(() => seen.files);
  core.serial(`${printer.marlin.position}\n T:20.00 /0.00 B:20.00 /0.00 @:0 B@:0\n`);
  core.client("gcode M114\nM105");
  await until(() => seen.log.length >= 5);
  expect(seen.log).toEqual([
    "> M114",
    `< ${printer.marlin.position}`,
    "< ok",
    "> M105",
    expect.stringMatching(/^< ok T:/),
  ]);
});

test("prints, pauses, resumes and cancels", async () => {
  const { core, seen, until } = setUp();
  await until(() => seen.files);
  core.client("print PARTS/BRACK~1.GCO");
  await until(() => job(seen) === "printing" && seen.state?.job.file);
  expect(seen.state?.job).toMatchObject({ file: "Parts/Bracket v3 (x4).gcode", total: 950_000 });
  core.client("pause");
  await until(() => job(seen) === "paused");
  const { done } = seen.state!.job;
  await expect(until(() => job(seen) !== "paused", 15)).rejects.toThrow("Not within");
  expect(seen.state!.job.done).toBeGreaterThanOrEqual(done);
  core.client("resume");
  await until(() => job(seen) === "printing");
  core.client("cancel");
  await until(() => job(seen) === "none");
});

test("notices a print resumed at the printer", async () => {
  const { core, seen, printer, until } = setUp();
  await until(() => seen.files);
  core.client("print CUBE.GCO");
  await until(() => seen.state?.job.done);
  core.client("pause");
  await until(() => job(seen) === "paused");
  await expect(until(() => false, 6)).rejects.toThrow();
  const { sent } = seen;
  const before = sent.length;
  printer.marlin.receive("M24"); // as if from the printer's own menu
  await until(() => job(seen) === "printing");
  expect(sent.slice(before)).not.toContain("M24");
});

test("tries other baud rates while nothing answers, and forgets waiting commands", async () => {
  const { core, seen, printer, until } = setUp({ on: false });
  core.client("print CUBE.GCO");
  await until(() => seen.baudChanges >= 3);
  expect(seen.state?.connected).toBe(false);
  printer.on = true;
  seen.sent.length = 0;
  await until(() => seen.files);
  expect(seen.sent).not.toContain("M24");
});

test("a printer that goes away is shown as disconnected, and found again", async () => {
  const { seen, printer, until } = setUp();
  await until(() => seen.state?.connected);
  printer.on = false;
  await until(() => !seen.state?.connected);
  expect(seen.state?.heaters).toEqual([]);
  printer.on = true;
  await until(() => seen.state?.connected);
});

test("reads several hotends once each", async () => {
  const { core, seen, until } = setUp();
  await until(() => seen.state?.connected);
  core.serial(
    " T:200.00 /210.00 B:59.90 /60.00 T0:200.00 /210.00 T1:25.00 /0.00 @:127 B@:0 @0:127\n",
  );
  await until(() => seen.state?.heaters.length === 3, 1);
  expect(seen.state?.heaters).toEqual([
    { id: "B", current: 59.9, target: 60 },
    { id: "T0", current: 200, target: 210 },
    { id: "T1", current: 25, target: 0 },
  ]);
});

const gcode = (size: number) =>
  Uint8Array.from({ length: size }, (_, i) => (i * 7 + (i >> 8)) & 0xff);

/** Uploads while time passes. Returns the error, empty when all went well. */
async function upload(t: ReturnType<typeof setUp>, name: string, data: Uint8Array, print = false) {
  await t.until(() => t.seen.files && job(t.seen) === "none");
  let result: string | undefined;
  void t.core.upload(name, data, print).then((error) => (result = error));
  await t.until(() => result !== undefined, 200);
  return result;
}

test("uploads a file, byte for byte", async () => {
  const t = setUp();
  const data = gcode(100_000);
  expect(await upload(t, "My part (v2).gcode", data)).toBe("");
  expect(t.printer.marlin.contents.get("My part (v2).gcode")).toEqual(data);
  await t.until(() => t.seen.files?.some((f) => f.name === "My part (v2).gcode"));
  expect(job(t.seen)).toBe("none");
});

test("uploads files of awkward sizes", async () => {
  const t = setUp();
  for (const size of [0, 1, 4095, 4096, 4097, 12_288]) {
    expect(await upload(t, `size${size}.gcode`, gcode(size))).toBe("");
    expect(t.printer.marlin.contents.get(`size${size}.gcode`)).toEqual(gcode(size));
  }
});

test("tells Marlin how a file from gcode-compress is packed", async () => {
  const t = setUp();
  const packed = (kind: string, ...sizes: number[]) =>
    Uint8Array.of(0, ...Buffer.from(`GC${kind}`), ...sizes, ...gcode(9000));
  expect(await upload(t, "deflate.gcode", packed("D", 15, 0, 1))).toBe("");
  expect(t.printer.marlin.packing).toEqual([0b110, 15, 0]);
  expect(t.printer.marlin.contents.get("deflate.gcode")).toEqual(gcode(9000));
  expect(await upload(t, "heatshrink.gcode", packed("H", 13, 5, 0))).toBe("");
  expect(t.printer.marlin.packing).toEqual([0b001, 13, 5]);
  expect(await upload(t, "plain.gcode", gcode(9000).fill(65, 0, 1))).toBe("");
  expect(t.printer.marlin.packing).toEqual([0]);
});

test("an upload survives lost and damaged packets", async () => {
  const t = setUp();
  let count = 0;
  t.printer.marlin.disturb = (packet) => {
    if (packet[3] !== 0x13) return undefined;
    count++;
    return count % 7 === 0 ? false : count % 5 === 0 ? true : undefined;
  };
  const data = gcode(150_000);
  expect(await upload(t, "rough.gcode", data)).toBe("");
  expect(t.printer.marlin.contents.get("rough.gcode")).toEqual(data);
});

test("prints a file after its upload", async () => {
  const t = setUp();
  expect(await upload(t, "now.gcode", gcode(400_000), true)).toBe("");
  await t.until(() => job(t.seen) === "printing");
});

test("a cancelled upload leaves no file, and the printer usable", async () => {
  const t = setUp();
  await t.until(() => t.seen.files);
  let result: string | undefined;
  t.printer.marlin.disturb = (packet) => (packet[3] === 0x13 ? false : undefined);
  void t.core.upload("half.gcode", gcode(200_000)).then((error) => (result = error));
  await t.until(() => job(t.seen) === "uploading");
  t.core.client("cancel");
  await t.until(() => result !== undefined);
  expect(result).toBe("Cancelled");
  t.printer.marlin.disturb = () => undefined;
  expect(t.printer.marlin.contents.size).toBe(0);
  expect(await upload(t, "whole.gcode", gcode(5000))).toBe("");
});

test("an answer that comes late does not make it forget an upload", async () => {
  const t = setUp();
  await t.until(() => t.seen.files);
  const result = t.core.upload("late.gcode", gcode(9000));
  t.core.serial("Not SD printing\n");
  let error: string | undefined;
  void result.then((e) => (error = e));
  await t.until(() => error !== undefined);
  expect(error).toBe("");
});

test("an upload can be cancelled before it starts", async () => {
  const t = setUp();
  await t.until(() => t.seen.files);
  const result = t.core.upload("early.gcode", gcode(9000));
  t.core.client("cancel");
  expect(await result).toBe("Cancelled");
  expect(await upload(t, "next.gcode", gcode(9000))).toBe("");
});

test("an upload is refused during a print", async () => {
  const t = setUp();
  await t.until(() => t.seen.files);
  t.core.client("print CUBE.GCO");
  await t.until(() => job(t.seen) === "printing");
  expect(await t.core.upload("no.gcode", gcode(10))).toBe("The printer is busy");
});

test("passes WiFi settings on", async () => {
  const { core, seen, until } = setUp({ on: false, setup: true });
  core.client("wifi My network\npass word");
  await until(() => seen.wifi && seen.state);
  expect(seen.wifi).toEqual(["My network", "pass word"]);
  expect(seen.state?.setup).toBe(true);
});
