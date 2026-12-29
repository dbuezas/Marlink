import { expect, test } from "bun:test";
import { ask } from "./ask.ts";

const state = (n: number) => JSON.stringify({ state: { n } });
const log = (n: number) => JSON.stringify({ log: `< line ${n}` });
const files = (from: number, name: string) =>
  JSON.stringify({ from, total: 3, files: [{ path: name }] });

const left = async (limit: number, messages: string[]) =>
  (await ask("G", [limit, ...messages].join("\n"))).split("\n").slice(0, -1);

test("messages keep their order", async () => {
  const messages = [log(1), state(1), log(2), files(0, "a"), files(1, "b"), files(2, "c"), log(3)];
  expect(await left(10000, messages)).toEqual(messages);
});

test("only the newest state and the newest list wait", async () => {
  const old = [state(1), files(0, "a"), files(1, "b"), log(1), files(2, "c")];
  const fresh = [state(2), files(0, "d"), files(1, "e"), files(2, "f")];
  expect(await left(10000, [...old, ...fresh])).toEqual([log(1), ...fresh]);
});

test("when it is full, the oldest lines of the terminal are lost, never the state or the list", async () => {
  const kept = [state(1), files(0, "a"), files(1, "b"), files(2, "c")];
  const logs = Array.from({ length: 500 }, (_, i) => log(i));
  const rest = await left(4000, [...kept, ...logs]);
  expect(rest.slice(0, 4)).toEqual(kept);
  const lines = rest.slice(4);
  expect(lines.length).toBeGreaterThan(20);
  expect(lines.length).toBeLessThan(60);
  expect(lines).toEqual(logs.slice(-lines.length));
  expect(await left(10, [...kept, ...logs])).toEqual(kept);
});
