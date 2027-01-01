import { expect, spyOn, test } from "bun:test";

test("notices a board that went away without a goodbye", async () => {
  let now = 1_000_000;
  let check = () => {};
  let answers = true;
  const sockets: Socket[] = [];
  class Socket {
    sent: string[] = [];
    closed = false;
    onopen = () => {};
    onmessage?: (event: { data: string }) => void;
    constructor() {
      sockets.push(this);
    }
    send(text: string) {
      this.sent.push(text);
    }
    close() {
      this.closed = true;
    }
  }
  const fakes = [
    spyOn(Date, "now").mockImplementation(() => now),
    spyOn(globalThis, "setInterval").mockImplementation(((work: () => void) => {
      check = work;
    }) as unknown as typeof setInterval),
    spyOn(globalThis, "fetch").mockImplementation((() =>
      answers
        ? Promise.resolve(new Response("{}"))
        : Promise.reject(new Error("timeout"))) as unknown as typeof fetch),
  ];
  const before = { WebSocket: globalThis.WebSocket, location: globalThis.location };
  Object.assign(globalThis, { WebSocket: Socket, location: { host: "marlink.local" } });
  try {
    await import("../web/src/connection.ts");
    const [socket] = sockets;
    if (!socket) throw new Error("No connection");
    const wait = async (ms: number) => {
      now += ms;
      check();
      await Bun.sleep(1);
    };
    socket.onopen();
    socket.onmessage?.({ data: '{"log":"< ok"}' });
    await wait(5000);
    expect(socket.sent).toEqual([]); // it talks
    await wait(10_000);
    expect(socket.sent).toEqual([""]);
    expect(socket.closed).toBe(false); // nothing new, but it is there
    answers = false;
    now += 10_000;
    check();
    socket.onmessage?.({ data: '{"log":"< busy"}' });
    await Bun.sleep(1);
    expect(socket.closed).toBe(false); // no answer, but it talks
    await wait(10_000);
    expect(socket.closed).toBe(true);
  } finally {
    Object.assign(globalThis, before);
    for (const fake of fakes) fake.mockRestore();
  }
});
