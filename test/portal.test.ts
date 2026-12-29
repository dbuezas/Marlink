import { expect, test } from "bun:test";
import { unescape } from "../dev/core.ts";
import type { Networks } from "../protocol/protocol.ts";

/** What the core answers to one line. */
async function ask(line: string): Promise<string> {
  const child = Bun.spawn([`${import.meta.dir}/../dist/marlink-host`], {
    stdin: "pipe",
    stdout: "pipe",
  });
  child.stdin.write(`${line}\n`);
  await child.stdin.end();
  const lines = (await new Response(child.stdout).text()).split("\n");
  return unescape(lines.find((answer) => answer[0] === line[0])?.slice(1) ?? "");
}

const question = (type: number) =>
  Buffer.concat([
    Buffer.from("123401000001000000000001", "hex"),
    Buffer.from("\x07captive\x05apple\x03com\0"),
    Buffer.from([0, type, 0, 1]),
    Buffer.from("0000290200000000000000", "hex"), // an additional record, as many ask with
  ]);

test("every name leads to the setup page", async () => {
  const answer = Uint8Array.fromHex(await ask(`A${question(1).toString("hex")}`));
  expect([...answer.subarray(0, 12)]).toEqual([0x12, 0x34, 0x84, 0, 0, 1, 0, 1, 0, 0, 0, 0]);
  expect([...answer.subarray(-6)]).toEqual([0, 4, 192, 168, 4, 1]);
});

test("there is no IPv6 address, and what is not a question gets no answer", async () => {
  const answer = Uint8Array.fromHex(await ask(`A${question(28).toString("hex")}`));
  expect([...answer.subarray(4, 12)]).toEqual([0, 1, 0, 0, 0, 0, 0, 0]);
  expect(await ask(`A${question(1).subarray(0, 20).toString("hex")}`)).toBe("");
  expect(await ask("A1234")).toBe("");
});

test("the networks to choose from: the strongest first, each once, without hidden ones", async () => {
  const { device, networks } = JSON.parse(
    await ask(String.raw`LFar\n-85\n1\nHome\n-70\n1\n\n-40\n1\nHome\n-50\n1\nCafe "1"\n-60\n0\n`),
  ) as Networks;
  expect(device).toBe("marlink");
  expect(networks).toEqual([
    { name: "Home", signal: 100, secure: true },
    { name: 'Cafe "1"', signal: 80, secure: false },
    { name: "Far", signal: 30, secure: true },
  ]);
});
