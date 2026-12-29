import { expect, test } from "bun:test";
import { setUp } from "./printer.ts";

const json = async (response: Promise<{ status: number; body: string }>) =>
  JSON.parse((await response).body);

test("says what Home Assistant asks for while idle", async () => {
  const t = setUp();
  expect((await t.core.octoprint("GET", "/api/printer")).status).toBe(409); // no printer yet
  await t.until(() => t.seen.state?.heaters.length);
  expect(await json(t.core.octoprint("GET", "/api/printer"))).toMatchObject({
    temperature: { tool0: { actual: 23, target: 0 }, bed: { actual: 23, target: 0 } },
    state: { text: "Operational", flags: { operational: true, printing: false, error: false } },
  });
  expect(await json(t.core.octoprint("GET", "/api/job"))).toEqual({
    job: { file: { name: null, origin: null, size: null }, estimatedPrintTime: null },
    progress: { completion: null, filepos: null, printTime: null, printTimeLeft: null },
    state: "Operational",
  });
});

test("pauses, resumes and cancels a print, and refuses what makes no sense", async () => {
  const t = setUp();
  await t.until(() => t.seen.files);
  const command = async (name: string, action?: string) =>
    (await t.core.octoprint("POST", "/api/job", JSON.stringify({ command: name, action }))).status;
  expect(await command("pause", "pause")).toBe(409);
  t.core.client("print BENCHY~1.GCO");
  await t.until(() => t.seen.state?.job.status === "printing");
  expect(await command("pause", "resume")).toBe(409);
  expect(await command("pause", "pause")).toBe(204);
  await t.until(() => t.seen.state?.job.status === "paused");
  expect(await command("pause", "resume")).toBe(204);
  await t.until(() => t.seen.state?.job.status === "printing");
  expect(await command("cancel")).toBe(204);
  await t.until(() => t.seen.state?.job.status === "none");
});

test("sends G-code", async () => {
  const t = setUp();
  const command = async (body: string) =>
    (await t.core.octoprint("POST", "/api/printer/command", body)).status;
  expect(await command('{"command":"M106 S255"}')).toBe(409); // no printer yet
  await t.until(() => t.seen.files);
  expect(await command('{"command":"M106 S255"}')).toBe(204);
  expect(await command('{ "commands" : [ "G91", "G1 X5", "" ] }')).toBe(204);
  await t.until(() => t.seen.sent.includes("G1 X5"), 2);
  expect(t.seen.sent.filter((line) => /^(M106|G)/.test(line))).toEqual([
    "M106 S255",
    "G91",
    "G1 X5",
  ]);
  const sent = t.seen.sent.length;
  for (const wrong of [
    "",
    "{}",
    '{"command":""}',
    '{"commands":[]}',
    '{"commands":"G28"}',
    '{"commands":["G28',
    '{"command":"G28\\nM112"}',
  ])
    expect(await command(wrong)).toBe(400);
  await expect(
    t.until(() => t.seen.sent.slice(sent).some((line) => /^(G28|M112)/.test(line)), 3),
  ).rejects.toThrow();
});

test("knows how long a print takes, without counting pauses", async () => {
  const t = setUp();
  await t.until(() => t.seen.files);
  t.core.client("print BENCHY~1.GCO"); // 4.2 MB at 15 KB/s: 280 s
  await t.until(() => (t.seen.state?.job.elapsed ?? 0) >= 100, 120);
  expect(t.seen.state!.job.left).toBeWithin(165, 196);
  t.core.client("pause");
  await t.until(() => t.seen.state?.job.status === "paused");
  const { elapsed } = t.seen.state!.job;
  await expect(t.until(() => false, 30)).rejects.toThrow();
  expect(t.seen.state!.job.elapsed).toBe(elapsed);
  expect(t.seen.sent).not.toContain("M31"); // it would cover the message on the printer's screen
  const { progress } = await json(t.core.octoprint("GET", "/api/job"));
  expect(progress.printTime).toBe(elapsed);
});

test("takes the time left from the slicer, and the speed into account", async () => {
  const t = setUp();
  await t.until(() => t.seen.files);
  const left = () => t.seen.state!.job.left;
  t.core.client("print BENCHY~1.GCO");
  await t.until(() => t.seen.state?.job.status === "printing");
  t.printer.marlin.timeLeft(0, 0); // a slicer that does not say it
  await expect(t.until(() => left() > 0, 5)).rejects.toThrow();
  t.printer.marlin.timeLeft(1, 50);
  await t.until(() => left() > 0, 1);
  expect(left()).toBeWithin(3000, 3035);
  const before = left();
  await expect(t.until(() => false, 20)).rejects.toThrow();
  expect(left()).toBeWithin(before - 23, before - 17);
  t.core.client("gcode M220 S200");
  await t.until(() => t.seen.state?.job.speed === 200, 10);
  expect(left()).toBeWithin(1450, 1520);
  t.printer.marlin.timeLeft(99, 0);
  await t.until(() => left() < 60, 1);
  expect(left()).toBeGreaterThan(0);
  expect(t.seen.log.filter((line) => line.includes("M73"))).toEqual([]);
  t.core.client("cancel");
  await t.until(() => t.seen.state?.job.status === "none", 5);
  t.core.client("print BENCHY~1.GCO");
  await t.until(() => (t.seen.state?.job.elapsed ?? 0) >= 60, 80);
  expect(left()).toBeWithin(180, 260); // its own guess again
});

test("asks once for the time of a print that was already running", async () => {
  const t = setUp();
  t.printer.marlin.receive("M23 BENCHY~1.GCO");
  t.printer.marlin.receive("M24");
  await t.until(() => (t.seen.state?.job.elapsed ?? 0) > 3700);
  expect(t.seen.state!.job.elapsed).toBeWithin(3700, 3800);
  await expect(t.until(() => false, 10)).rejects.toThrow();
  expect(t.seen.sent.filter((line) => line === "M31")).toHaveLength(1);
});

test("sets temperatures", async () => {
  const t = setUp();
  await t.until(() => t.seen.files);
  const { status } = await t.core.octoprint(
    "POST",
    "//api/printer/bed",
    '{"command": "target", "target": 60, "offset": 0}',
  );
  expect(status).toBe(204);
  await t.core.octoprint(
    "POST",
    "/api/printer/tool",
    '{"targets": {"tool0": 205}, "command": "target"}',
  );
  await t.until(() => t.printer.marlin.bed.target === 60 && t.printer.marlin.hotend.target === 205);
});
