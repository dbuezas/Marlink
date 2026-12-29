import { expect, test } from "bun:test";
import { isNewer } from "../web/src/versions.ts";

test("compares versions by number", () => {
  expect(isNewer("0.10.0", "0.9.1")).toBe(true);
  expect(isNewer("v1.0", "0.9.9")).toBe(true);
  expect(isNewer("0.3.1", "0.3.1")).toBe(false);
  expect(isNewer("0.3.0", "0.3.1")).toBe(false);
  expect(isNewer("0.3", "0.3.1")).toBe(false);
  expect(isNewer("0.3.1", "0.3")).toBe(true);
});
