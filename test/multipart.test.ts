import { expect, test } from "bun:test";
import { startCore } from "../dev/core.ts";

async function parse(body: Uint8Array, boundary: string, piece: number) {
  const result = Promise.withResolvers<string>();
  const core = startCore({ serial() {}, broadcast() {}, multipart: result.resolve });
  core.multipart(boundary, piece, body);
  const [filename, print, last, hex = ""] = (await result.promise).split("\n");
  core.stop();
  return { filename, print: print === "1", last: Number(last), data: Uint8Array.fromHex(hex) };
}

// Near misses of the boundary, at every position relative to the reads.
const tricky = new TextEncoder().encode(
  Array.from({ length: 900 }, (_, i) => `G1 X${i}\r\n--${"-".repeat(i % 30)}`).join(""),
);

test.each([1, 7, 1460, 5000])(
  "finds the file in what a slicer sends, %d bytes at a time",
  async (piece) => {
    const form = new FormData();
    form.append("print", "true");
    form.append("path", "");
    form.append("file", new File([tricky], "My part.gcode"));
    const response = new Response(form);
    const boundary = response.headers
      .get("Content-Type")!
      .split("boundary=")[1]!
      .replaceAll('"', "");
    const result = await parse(await response.bytes(), boundary, piece);
    expect(result).toEqual({ filename: "My part.gcode", print: true, last: 0, data: tricky });
  },
);

test("a body that stops early is an error, not a shorter file", async () => {
  const body = 'x--B\r\nContent-Disposition: form-data; name="file"; filename="a.g"\r\n\r\nG28\nG1';
  const result = await parse(new TextEncoder().encode(body.slice(1)), "B", 1000);
  expect(result.last).toBe(-1);
});

test("a form without a file", async () => {
  const body = '--B\r\nContent-Disposition: form-data; name="print"\r\n\r\ntrue\r\n--B--\r\n';
  expect((await parse(new TextEncoder().encode(body), "B", 1000)).filename).toBe("no file");
});
