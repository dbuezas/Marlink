import { expect, test } from "bun:test";
import { FakeMarlin } from "../dev/fake-marlin.ts";
import { joinFiles, type State } from "../protocol/protocol.ts";
import { setUp, upload } from "./printer.ts";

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
  await until(() => job(seen) === "printing" && seen.state?.job.total);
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

for (const parks of ["silently", "asking"] as const) {
  test(`resumes and cancels a print whose head is parked ${parks}`, async () => {
    const { core, seen, printer, until } = setUp();
    printer.marlin.parks = parks;
    await until(() => seen.files);
    core.client("print PARTS/BRACK~1.GCO");
    await until(() => job(seen) === "printing");
    for (const command of ["resume", "cancel"]) {
      core.client("pause");
      await until(() => job(seen) === "paused");
      await expect(until(() => job(seen) !== "paused", 15)).rejects.toThrow("Not within");
      core.client(command);
      await until(() => job(seen) === (command === "resume" ? "printing" : "none"), 5);
    }
  });

  test(`resumes even when asked before the head is parked ${parks}`, async () => {
    const { core, seen, printer, until } = setUp();
    printer.marlin.parks = parks;
    await until(() => seen.files);
    core.client("print PARTS/BRACK~1.GCO");
    await until(() => job(seen) === "printing");
    core.client("pause");
    core.client("resume");
    await until(() => seen.sent.includes("M24") && printer.marlin.isPrinting, 5);
    await until(() => job(seen) === "printing", 5);
  });
}

test("asks what Marlin asks, and passes on the answer", async () => {
  const { core, seen, printer, until } = setUp();
  const buttons = () => seen.state?.question.buttons.map(({ name }) => name).join();
  await until(() => seen.files);
  core.client("print PARTS/BRACK~1.GCO");
  await until(() => job(seen) === "printing");
  printer.marlin.runOut();
  await until(() => buttons() === "PurgeMore,DisableRunout" && job(seen) === "paused", 5);
  expect(seen.state?.question.text).toBe("Paused");
  // Not a button of this question, so nothing is sent.
  core.client("answer Continue");
  await expect(until(() => printer.marlin.isPrinting, 5)).rejects.toThrow("Not within");
  expect(seen.sent.filter((line) => line.startsWith("M876"))).toEqual([]);
  core.client("answer PurgeMore");
  await until(() => buttons() === "", 5);
  await until(() => buttons() === "PurgeMore,DisableRunout", 5);
  core.client("answer DisableRunout");
  await until(() => printer.marlin.isPrinting && buttons() === "" && job(seen) === "printing", 5);
  expect(seen.sent.filter((line) => line.startsWith("M876"))).toEqual(["M876 S0", "M876 S1"]);
});

for (const autoReport of [true, false])
  test(`shows the temperatures during a long G28 if Marlin reports them: ${autoReport}`, async () => {
    const { core, seen, printer, until } = setUp();
    printer.marlin.autoReport = autoReport;
    const hotend = () => seen.state?.heaters[0]?.current ?? 0;
    await until(() => seen.files && hotend());
    core.client("gcode M104 S200\nG28");
    await until(() => seen.sent.includes("G28"));
    const live = until(() => hotend() > 60, 15);
    if (autoReport) await live;
    else await expect(live).rejects.toThrow("Not within");
    await until(() => hotend() > 150, 30);
    expect(seen.sent.includes("M155 S2")).toBe(autoReport);
    // Reports are no news: they stay out of the terminal.
    expect(seen.log.filter((line) => /T:|M155/.test(line))).toEqual([]);
  });

test("Marlin reports no temperatures during an upload, and does again after it", async () => {
  const t = setUp();
  await t.until(() => t.printer.marlin.reportEvery === 2);
  let during = 0;
  t.printer.marlin.disturb = () => {
    during = Math.max(during, t.printer.marlin.reportEvery);
    return undefined;
  };
  expect(await upload(t, "a.gcode", gcode(20))).toBe("");
  expect(during).toBe(0);
  await t.until(() => t.printer.marlin.reportEvery === 2, 5);
});

test("reads the list of files once after several uploads", async () => {
  const t = setUp();
  await t.until(() => t.seen.files);
  const lists = () => t.seen.sent.filter((line) => line.startsWith("M20")).length;
  const before = lists();
  for (const name of ["a.gcode", "b.gcode", "c.gcode"])
    expect(await upload(t, name, gcode(20))).toBe("");
  expect(lists()).toBe(before);
  await t.until(() => t.seen.files?.some(({ name }) => name === "c.gcode"), 5);
  expect(lists()).toBe(before + 1);
});

test("asks for the reports again after a restart of the printer", async () => {
  const { core, printer, until } = setUp();
  await until(() => printer.marlin.reportEvery === 2);
  printer.marlin.reportEvery = 0;
  core.serial("start\n");
  await until(() => printer.marlin.reportEvery === 2, 10);
});

test("offers to go on when Marlin waits and does not say for what", async () => {
  const { core, seen, printer, until } = setUp();
  const buttons = () => seen.state?.question.buttons.map(({ name }) => name).join();
  printer.marlin.parks = "silently";
  printer.marlin.hostActions = false;
  await until(() => seen.files);
  core.client("print PARTS/BRACK~1.GCO");
  await until(() => job(seen) === "printing");
  core.client("pause");
  await until(() => buttons() === "Continue", 5);
  expect(printer.marlin.isPrinting).toBe(false);
  core.client("answer Continue");
  await until(() => printer.marlin.isPrinting && buttons() === "", 5);
  expect(seen.sent.filter((line) => /M108|M876/.test(line))).toEqual(["M108"]);
  await expect(until(() => buttons() !== "", 10)).rejects.toThrow("Not within");
});

test("a question answered at the printer goes away", async () => {
  const { seen, printer, until } = setUp();
  await until(() => seen.files);
  printer.marlin.runOut();
  await until(() => seen.state?.question.buttons.length === 2, 5);
  printer.marlin.answerOnScreen();
  await until(() => seen.state?.question.buttons.length === 0, 5);
});

for (const emergencyParser of [false, true])
  test(`goes on when a cancel loses the commands behind it, emergency parser ${emergencyParser}`, async () => {
    const { core, seen, printer, until } = setUp();
    printer.marlin.emergencyParser = emergencyParser;
    await until(() => seen.files);
    core.client("print PARTS/BRACK~1.GCO");
    await until(() => job(seen) === "printing");
    core.client("cancel");
    core.client("gcode M104 S50");
    await until(() => job(seen) === "none" && printer.marlin.hotend.target === 50, 3);
    core.client("print PARTS/BRACK~1.GCO");
    await until(() => job(seen) === "printing");
    printer.marlin.cancelOnScreen();
    await until(() => job(seen) === "none", 10);
    expect(seen.state?.connected).toBe(true);
  });

test("cancels a print that is still heating", async () => {
  const { core, seen, printer, until } = setUp();
  printer.marlin.heatsFirst = true;
  await until(() => seen.files);
  core.client("print PARTS/BRACK~1.GCO");
  await until(() => printer.marlin.hotend.current > 40);
  expect(seen.state?.job.file).toBe("Parts/Bracket v3 (x4).gcode");
  expect(seen.sent).not.toContain("M108");
  core.client("cancel");
  await until(() => printer.marlin.hotend.target === 0 && job(seen) === "none", 5);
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
  await until(() => seen.baudRates.length >= 4);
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

test("sends a long file list in parts that fit into a packet", async () => {
  const { core, seen, printer, until } = setUp();
  const files = Array.from({ length: 100 }, (_, i) => ({
    path: `LONG/PART~${i}.GCO`,
    size: 1000 + i,
    name: `Long/${"A part with a long name ".repeat(i % 5)}${i}.gcode`,
  }));
  printer.marlin.files = files;
  await until(() => seen.files);
  expect(seen.files).toEqual(files);
  expect(seen.fileParts.length).toBeGreaterThan(5);
  expect(Math.max(...seen.fileParts)).toBeLessThan(1400);
  printer.marlin.files = [];
  seen.fileParts = [];
  core.client("files");
  await until(() => seen.fileParts.length);
  expect(seen.files).toEqual([]);
});

test("a file list with a part missing is not shown", () => {
  const file = (path: string) => ({ path, name: path, size: 1 });
  const join = joinFiles();
  expect(join({ files: [file("C")], from: 2, total: 3 })).toBeUndefined();
  expect(join({ files: [file("A")], from: 0, total: 3 })).toBeUndefined();
  expect(join({ files: [file("C")], from: 2, total: 3 })).toBeUndefined();
  expect(join({ files: [file("A"), file("B")], from: 0, total: 3 })).toBeUndefined();
  expect(join({ files: [file("C")], from: 2, total: 3 })).toHaveLength(3);
  expect(join({ files: [file("A")] })).toHaveLength(1);
});

test("says how the last print ended", async () => {
  const { core, seen, printer, until } = setUp();
  await until(() => seen.files);
  expect(seen.state?.last.result).toBe("none");
  core.client("print CUBE.GCO"); // 310 KB at 15 KB/s
  await until(() => seen.state?.last.result === "finished", 60);
  expect(seen.state?.last.file).toBe("cube.gco");
  expect(seen.state?.last.elapsed).toBeWithin(17, 25);
  core.client("print PARTS/BRACK~1.GCO");
  await until(() => seen.state?.job.done);
  core.client("cancel");
  await until(() => seen.state?.last.result === "cancelled", 5);
  expect(seen.state?.last.file).toBe("Parts/Bracket v3 (x4).gcode");
  core.client("print BENCHY~1.GCO");
  await until(() => seen.state?.job.done);
  printer.marlin.cancelOnScreen();
  await until(() => seen.state?.last.file.startsWith("Benchy") && job(seen) === "none", 20);
  expect(seen.state?.last.result).toBe("cancelled");
});

test("says why the printer stopped, until it is restarted", async () => {
  const { core, seen, printer, until } = setUp();
  await until(() => seen.files);
  core.client("print PARTS/BRACK~1.GCO");
  await until(() => seen.state?.job.done);
  printer.marlin.halt();
  const reason = "Heating failed, system stopped! Heater_ID: E0";
  await until(() => seen.state?.halted === reason, 2);
  expect(seen.state?.last.result).toBe("failed");
  await until(() => !seen.state?.connected, 30);
  expect(seen.state?.halted).toBe(reason);
  const { status, body } = await core.octoprint("GET", "/api/printer");
  expect(status).toBe(200);
  expect(JSON.parse(body)).toMatchObject({
    state: { text: "Error", flags: { error: true, operational: false, printing: false } },
  });
  printer.marlin.restart();
  await until(() => seen.state?.connected && !seen.state.halted, 60);
  expect(seen.state?.last.result).toBe("failed");
});

test("deletes a file, but not during a print", async () => {
  const { core, seen, printer, until } = setUp();
  await until(() => seen.files);
  const deletions = () => seen.sent.filter((line) => line.startsWith("M30"));
  core.client("remove CUBE.GCO");
  await until(() => seen.files?.length === 2, 5);
  expect(deletions()).toEqual(["M30 CUBE.GCO"]);
  core.client("remove NOBODY~1.GCO"); // not in the list
  // Somebody starts a print at the printer, and Marlink does not know yet.
  await until(() => !printer.marlin.isPrinting);
  printer.marlin.receive("M23 BENCHY~1.GCO\nM24\n");
  expect(job(seen)).toBe("none");
  core.client("remove PARTS/BRACK~1.GCO");
  await until(() => job(seen) === "printing", 5);
  core.client("remove PARTS/BRACK~1.GCO");
  await expect(until(() => !printer.marlin.isPrinting, 5)).rejects.toThrow("Not within");
  expect(deletions()).toHaveLength(1);
  core.client("cancel");
  await until(() => job(seen) === "none" && !printer.marlin.isPrinting, 5);
  core.client("print BENCHY~1.GCO"); // and somebody else deletes a file at once
  core.client("remove PARTS/BRACK~1.GCO");
  await until(() => job(seen) === "printing", 5);
  await expect(until(() => !printer.marlin.isPrinting, 5)).rejects.toThrow("Not within");
  expect(deletions()).toHaveLength(1);
});

test("deletes several files at once", async () => {
  const { core, seen, until } = setUp();
  await until(() => seen.files?.length === 3);
  core.client("remove CUBE.GCO");
  core.client("remove PARTS/BRACK~1.GCO");
  core.client("remove CUBE.GCO"); // a second click
  await until(() => seen.files?.length === 1, 5);
  expect(seen.sent.filter((line) => line.startsWith("M30"))).toEqual([
    "M30 CUBE.GCO",
    "M30 PARTS/BRACK~1.GCO",
  ]);
});

test("reads the files again after one is deleted", async () => {
  const { core, seen, until } = setUp();
  await until(() => seen.files?.length === 3);
  core.client("gcode M30 cube.gco");
  await until(() => seen.files?.length === 2, 5);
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

test("uploads a file, byte for byte", async () => {
  const t = setUp();
  const data = gcode(100_000);
  expect(await upload(t, "My part (v2).gcode", data)).toBe("");
  expect(t.printer.marlin.contents.get("My part (v2).gcode")).toEqual(data);
  await t.until(() => t.seen.files?.some((f) => f.name === "My part (v2).gcode"));
  expect(job(t.seen)).toBe("none");
});

test("shows and changes the print speed", async () => {
  const { core, seen, printer, until } = setUp();
  await until(() => seen.files);
  expect(seen.state?.job.speed).toBe(0);
  core.client("print CUBE.GCO");
  await until(() => seen.state?.job.speed === 100, 5);
  core.client("gcode M220 S150");
  await until(() => seen.state?.job.speed === 150, 1);
  printer.marlin.speed = 80; // somebody turned the knob
  await until(() => seen.state?.job.speed === 80, 5);
});

test("remembers the baud rate", async () => {
  const first = setUp({ printerBaud: 1000000 });
  await first.until(() => first.seen.state?.connected);
  expect(first.seen.baudRates).toEqual([115200, 250000, 500000, 1000000]);
  expect(first.seen.keptBaud).toEqual({ fixed: 0, last: 1000000 });

  const next = setUp({ printerBaud: 1000000, baud: first.seen.keptBaud, on: false });
  await next.until(() => next.seen.baudRates.length === 3);
  expect(next.seen.baudRates).toEqual([1000000, 115200, 1000000]); // Marlin was still starting
  next.printer.on = true;
  await next.until(() => next.seen.state?.connected, 4);
  expect(next.seen.state?.baud).toEqual({ rate: 1000000, automatic: true });
});

test("uses only the baud rate that somebody chose", async () => {
  const { core, seen, until } = setUp({ printerBaud: 250000, baud: { fixed: 0, last: 250000 } });
  await until(() => seen.state?.connected);
  core.client("baud 123");
  core.client("baud 500000");
  await until(() => seen.keptBaud);
  expect(seen.keptBaud).toEqual({ fixed: 500000, last: 250000 });
  await until(() => seen.state?.connected === false);
  await until(() => seen.baudRates.length >= 5);
  expect(new Set(seen.baudRates.slice(1))).toEqual(new Set([500000]));
  expect(seen.state?.baud).toEqual({ rate: 500000, automatic: false });
  core.client("baud auto");
  await until(() => seen.state?.connected);
  expect(seen.keptBaud).toEqual({ fixed: 0, last: 250000 });
});

test("finds a printer that was left in binary mode", async () => {
  const { printer, seen, until } = setUp();
  printer.marlin.receive("M28 B1\n");
  await until(() => seen.state?.connected, 5);
  expect(seen.baudRates).toHaveLength(1);
});

test("uploads over serial when SPI does not work", async () => {
  const t = setUp();
  t.printer.spiWorks = false;
  const data = gcode(20_000);
  expect(await upload(t, "spi.gcode", data)).toBe("");
  expect(t.printer.marlin.contents.get("spi.gcode")).toEqual(data);
  expect(t.printer.spiPackets).toBe(1); // one try, then no more
});

test("a refused upload deletes no other file", async () => {
  const t = setUp();
  await t.until(() => t.seen.files);
  const before = t.printer.marlin.files.map((f) => f.name);
  t.printer.marlin.disk = "broken";
  expect(await upload(t, "new.gcode", gcode(100))).toBe("The printer cannot write the file");
  expect(t.printer.marlin.files.map((f) => f.name)).toEqual(before);
});

test("says why Marlin refuses a file, and nothing that is not the reason", async () => {
  const t = setUp();
  const { marlin } = t.printer;
  marlin.disk = "broken";
  marlin.refusal = "G-code delta needs BINARY_FILE_TRANSFER_GCODE_DELTA";
  const file = packed("N", 0, 0, 1);
  expect(await upload(t, "why.gcode", file)).toBe(
    "The printer cannot unpack or write the file: G-code delta needs BINARY_FILE_TRANSFER_GCODE_DELTA",
  );
  marlin.disk = "full";
  expect(await upload(t, "why.gcode", file)).toBe("The printer cannot unpack or write the file");
  expect(await upload(t, "why.gcode", gcode(9000))).toBe("The printer cannot write the file");
});

test("replaces what Marlin does not take in a file name", async () => {
  const t = setUp();
  expect(await upload(t, 'a+b=c,d;e[f] (g) & @h "i".gcode', gcode(100))).toBe("");
  expect([...t.printer.marlin.contents.keys()]).toEqual(["a_b_c_d_e_f_ (g) & @h _i_.gcode"]);
});

test("uploads to a Marlin with small packets", async () => {
  const t = setUp();
  t.printer.marlin.packetSize = 96;
  const data = gcode(20_000);
  expect(await upload(t, "small.gcode", data)).toBe("");
  expect(t.printer.marlin.contents.get("small.gcode")).toEqual(data);
});

test("uploads files of awkward sizes", async () => {
  const t = setUp();
  for (const size of [0, 1, 4095, 4096, 4097, 12_288]) {
    expect(await upload(t, `size${size}.gcode`, gcode(size))).toBe("");
    expect(t.printer.marlin.contents.get(`size${size}.gcode`)).toEqual(gcode(size));
  }
});

const packed = (kind: string, ...sizes: number[]) =>
  Uint8Array.of(0, ...Buffer.from(`GC${kind}`), ...sizes, ...gcode(9000));

test("the official Marlin gets no file that it would save without unpacking it", async () => {
  const t = setUp();
  const { marlin } = t.printer;
  marlin.transfer = "0.1.0:compression:heatshrink,8,4";
  for (const file of [
    packed("N", 0, 0, 1),
    packed("D", 15, 0, 0),
    packed("D", 15, 0, 1),
    packed("H", 13, 5, 0),
    packed("H", 8, 4, 1),
  ])
    expect(await upload(t, "packed.gcode", file)).toContain("cannot unpack this file");
  expect(marlin.contents.size).toBe(0);
  // What it can read goes on working.
  expect(await upload(t, "heatshrink.gcode", packed("H", 8, 4, 0))).toBe("");
  expect(marlin.packing).toBe(1);
  expect(await upload(t, "plain.gcode", gcode(9000))).toBe("");
  expect(marlin.contents.get("plain.gcode")).toEqual(gcode(9000));
  marlin.transfer = "0.1.0:compression:none";
  expect(await upload(t, "none.gcode", packed("H", 8, 4, 0))).toContain("cannot unpack this file");
  expect(marlin.contents.has("none.gcode")).toBe(false);
});

test("tells Marlin how a file from gcode-compress is packed", async () => {
  const t = setUp();
  const { marlin } = t.printer;
  expect(await upload(t, "delta.gcode", packed("N", 0, 0, 1))).toBe("");
  expect(marlin.packing).toBe(2);
  expect(marlin.contents.get("delta.gcode")).toEqual(gcode(9000));
  expect(await upload(t, "heatshrink.gcode", packed("H", 8, 4, 0))).toBe("");
  expect(marlin.packing).toBe(1);
  expect(await upload(t, "plain.gcode", gcode(9000).fill(65, 0, 1))).toBe("");
  expect(marlin.packing).toBe(0);
  // What no Marlin unpacks.
  for (const file of [packed("H", 13, 5, 0), packed("H", 8, 4, 1), packed("D", 15, 0, 0)])
    expect(await upload(t, "other.gcode", file)).toContain("cannot unpack this file");
  expect(marlin.contents.has("other.gcode")).toBe(false);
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

test("an emergency stop does not wait for an upload that waits", async () => {
  const t = setUp();
  await t.until(() => t.seen.files);
  t.core.client("gcode G28");
  await t.until(() => t.seen.sent.at(-1) === "G28");
  const result = t.core.upload("early.gcode", gcode(9000));
  t.core.client("gcode M112");
  expect(await result).toBe("Stopped by M112");
  await t.core.octoprint("GET", "/api/version");
  expect(t.seen.sent.at(-1)).toBe("M112");
});

test("an upload cut by a restart of the printer sends nothing more", async () => {
  const t = setUp();
  await t.until(() => t.seen.files);
  let packets = 0;
  t.printer.marlin.disturb = (packet) => {
    if (packet[3] === 0x13) packets++;
    return packet[3] === 0x13 ? false : undefined;
  };
  for (const says of [
    "",
    "ok1start\n",
    "echo:Binary transfer: no packet for 10 s, back to G-code\n",
  ]) {
    let result: string | undefined;
    packets = 0;
    void t.core.upload("cut.gcode", gcode(50_000)).then((error) => (result = error));
    await t.until(() => packets);
    const before = t.printer.spiPackets;
    if (says) t.core.serial(says);
    else t.printer.marlin.restart();
    await t.until(() => result !== undefined);
    expect(result).toBe(
      says.startsWith("echo") ? "The printer gave the transfer up" : "The printer restarted",
    );
    expect(t.printer.spiPackets).toBe(before);
    t.seen.state = undefined;
    t.printer.marlin.restart();
    await t.until(() => t.seen.state?.connected);
  }
  t.printer.marlin.disturb = () => undefined;
  expect(await upload(t, "whole.gcode", gcode(5000))).toBe("");
});

test("an upload whose last write fails leaves no file", async () => {
  const t = setUp();
  t.printer.marlin.failsLate = true;
  expect(await upload(t, "part.gcode", gcode(100))).toBe("The printer cannot write the file");
  expect(t.printer.marlin.contents.size).toBe(0);
});

test("noise on the serial port breaks neither the list of files nor the JSON", async () => {
  const t = setUp();
  await t.until(() => t.seen.files);
  t.core.serial("Begin file list\nA.GCO 12 a long\0 name\nEnd file list\n");
  // A line that is too long is cut, here in the middle of a character.
  t.core.serial(`x${"é".repeat(300)}\n`);
  await t.until(() => t.seen.log.some((line) => line.includes("é")));
  expect(t.seen.files).toEqual([{ path: "A.GCO", name: "a long name", size: 12 }]);
  expect(t.seen.log.find((line) => line.includes("é"))).toBe(`< x${"é".repeat(255)}?`);
});

test("takes WiFi settings only during the first setup", async () => {
  const { core, seen, until } = setUp({ on: false });
  core.client("wifi My network\npass word");
  await until(() => seen.state);
  expect(seen.wifi).toBeUndefined();
});
