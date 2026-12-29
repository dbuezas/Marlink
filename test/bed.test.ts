import { expect, test } from "bun:test";
import { bedOf } from "../web/src/bed.ts";
import { setUp } from "./printer.ts";

test("finds the heights of the bed in the terminal", async () => {
  const { core, seen, printer, until } = setUp();
  await until(() => seen.files);
  core.client("gcode M420 V");
  await until(() => seen.log.some((line) => line.includes("Invalid mesh")), 5);
  expect(bedOf(seen.log)).toBe("none");
  printer.marlin.mesh = [
    [0.12, -0.035, undefined],
    [0.08, 0, 0.045],
  ];
  core.client("gcode M420 V");
  await until(() => Array.isArray(bedOf(seen.log)), 5);
  expect(bedOf(seen.log)).toEqual(printer.marlin.mesh);
});

test("shows no bed that is incomplete", () => {
  const lines = ["Bilinear Leveling Grid:", "0 1", "0 +0.100 -0.200", "1 +0.300 +0.400"];
  const bed = [
    [0.1, -0.2],
    [0.3, 0.4],
  ];
  expect(bedOf([])).toBeUndefined();
  expect(bedOf(lines.slice(0, 3))).toBeUndefined();
  expect(bedOf(lines.toSpliced(2, 1))).toBeUndefined(); // a lost line
  expect(bedOf(lines)).toEqual(bed);
  expect(bedOf(lines.toSpliced(3, 0, "T:23.0 /0.0 B:23.0 /0.0"))).toEqual(bed);
  // Marlin can add a finer one, which it calculates.
  const finer = [
    "Subdivided with CATMULL ROM Leveling Grid:",
    "0 1 2",
    "0 +0.10000 +0.00000 -0.20000",
  ];
  expect(bedOf([...lines, ...finer])).toEqual(bed);
});
