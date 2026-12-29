// Runs the firmware's real core (firmware/host) as a child process.
export const escape = (text: string) => text.replaceAll("\\", "\\\\").replaceAll("\n", "\\n");
export const unescape = (text: string) =>
  text.replace(/\\(.)/g, (_, c: string) => (c === "n" ? "\n" : c));

export interface BaudSettings {
  fixed: number;
  last: number;
}
export interface CoreEvents {
  serial(data: string): void;
  broadcast(json: string): void;
  baudRate?(rate: number): void;
  keepBaud?(baud: BaudSettings): void;
  packet?(data: Uint8Array, spi: boolean): void;
  multipart?(result: string): void;
  wifi?(name: string, password: string): void;
}

export function startCore(
  events: CoreEvents,
  { setup = false, baud = { fixed: 0, last: 0 } } = {},
) {
  const child = Bun.spawn(
    [
      `${import.meta.dir}/../dist/marlink-host`,
      setup ? "1" : "0",
      String(baud.fixed),
      String(baud.last),
    ],
    { stdin: "pipe", stdout: "pipe", stderr: "inherit" },
  );
  // The upload that runs, if any: same steps as the web server's in firmware/esp32/web.cpp.
  let ready = Promise.withResolvers<number>();
  let ended = Promise.withResolvers<string>();
  const responses: ((response: { status: number; body: string }) => void)[] = [];
  const flow = { blocks: 0, over: false };
  let released = Promise.withResolvers<void>();
  let stopped = false;
  const frame = (type: string, data = "") => {
    if (stopped) return; // the pretend printer may still answer what came before
    child.stdin.write(`${type}${escape(data)}\n`);
    child.stdin.flush();
  };

  void (async () => {
    const decoder = new TextDecoder();
    let rest = "";
    for await (const chunk of child.stdout) {
      const lines = (rest + decoder.decode(chunk, { stream: true })).split("\n");
      rest = lines.pop() ?? "";
      for (const line of lines) {
        const data = unescape(line.slice(1));
        if (line[0] === "S") events.serial(data);
        else if (line[0] === "B") events.broadcast(data);
        else if (line[0] === "P" || line[0] === "Q")
          events.packet?.(Uint8Array.fromHex(data), line[0] === "Q");
        else if (line[0] === "H") {
          const end = data.indexOf("\n");
          responses.shift()?.({ status: Number(data.slice(0, end)), body: data.slice(end + 1) });
        } else if (line[0] === "M") events.multipart?.(data);
        else if (line[0] === "Y") ready.resolve(Number(data));
        else if (line[0] === "O") {
          ended.resolve(data);
          ready.resolve(0);
          released.resolve();
        } else if (line[0] === "F") {
          flow.blocks--;
          released.resolve();
          released = Promise.withResolvers();
        } else if (line[0] === "R") events.baudRate?.(Number(data));
        else if (line[0] === "K") {
          const [fixed = 0, last = 0] = data.split("\n").map(Number);
          events.keepBaud?.({ fixed, last });
        } else if (line[0] === "W") {
          const [name = "", password = ""] = data.split("\n");
          events.wifi?.(name, password);
        }
      }
    }
  })();

  /** Returns what went wrong, or nothing. */
  async function upload(name: string, data: Uint8Array, print = false): Promise<string> {
    ready = Promise.withResolvers();
    ended = Promise.withResolvers();
    flow.over = false;
    void ended.promise.then(() => (flow.over = true));
    frame("U", `${name}\n${data.length}\n${data.subarray(0, 7).toHex()}`);
    // A file from gcode-compress: its header is for Marlink only.
    if (Buffer.from(data.subarray(0, 3)).equals(Buffer.from("\0GC"))) data = data.subarray(7);
    const size = await ready.promise;
    for (let at = 0; at < data.length && !flow.over; at += size) {
      while (flow.blocks >= 5 && !flow.over) await released.promise;
      flow.blocks++;
      frame("D", data.subarray(at, at + size).toHex());
    }
    if (!flow.over) frame("E", print ? "1" : "0");
    return ended.promise;
  }

  /** A request of OctoPrint's API. */
  const octoprint = (method: string, path: string, body = "") =>
    new Promise<{ status: number; body: string }>((resolve) => {
      responses.push(resolve);
      frame("H", `${method}\n${path}\n${body}`);
    });

  return {
    upload,
    octoprint,
    multipart: (boundary: string, piece: number, body: Uint8Array) =>
      frame("M", `${boundary}\n${piece}\n${body.toHex()}`),
    cancelUpload: (reason: string) => frame("X", reason),
    serial: (data: string) => frame("S", data),
    client: (message: string) => frame("C", message),
    clientConnected: () => frame("N"),
    tick: (ms: number) => frame("T", String(Math.round(ms))),
    stop() {
      stopped = true;
      child.kill();
    },
    exited: child.exited,
  };
}
