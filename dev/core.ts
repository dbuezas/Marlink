// Runs the firmware's real core (firmware/host) as a child process.
const escape = (text: string) => text.replaceAll("\\", "\\\\").replaceAll("\n", "\\n");
const unescape = (text: string) => text.replace(/\\(.)/g, (_, c: string) => (c === "n" ? "\n" : c));

export interface CoreEvents {
  serial(data: string): void;
  broadcast(json: string): void;
  nextBaudRate?(): void;
  wifi?(name: string, password: string): void;
}

export function startCore(events: CoreEvents, { setup = false } = {}) {
  const child = Bun.spawn(
    [`${import.meta.dir}/../dist/marlink-host`, ...(setup ? ["--setup"] : [])],
    { stdin: "pipe", stdout: "pipe", stderr: "inherit" },
  );
  const frame = (type: string, data = "") => {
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
        else if (line[0] === "R") events.nextBaudRate?.();
        else if (line[0] === "W") {
          const [name = "", password = ""] = data.split("\n");
          events.wifi?.(name, password);
        }
      }
    }
  })();

  return {
    serial: (data: string) => frame("S", data),
    client: (message: string) => frame("C", message),
    clientConnected: () => frame("N"),
    tick: (ms: number) => frame("T", String(Math.round(ms))),
    stop: () => child.kill(),
    exited: child.exited,
  };
}
