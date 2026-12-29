// `bun dev`: the web UI with the firmware's real core and a pretend printer, on this computer.
// Reload the page to see changes in web/. Add --setup to see the first start without WiFi.
import type { ServerWebSocket } from "bun";
import { startCore } from "./core.ts";
import { FakeMarlin } from "./fake-marlin.ts";
import type { Networks } from "../protocol/protocol.ts";

const clients = new Set<ServerWebSocket>();
const marlin = new FakeMarlin((text) => core.serial(text));
marlin.mesh = [0, 1, 2, 3, 4].map((y) => [0, 1, 2, 3, 4, 5].map((x) => Math.sin(x / 2 + y) / 8));
const core = startCore(
  {
    serial: (data) => marlin.receive(data),
    packet: (data) => marlin.packet(data),
    broadcast: (json) => clients.forEach((client) => client.send(json)),
    wifi: (name) => console.log(`WiFi settings received for "${name}"`),
  },
  { setup: process.argv.includes("--setup") },
);

setInterval(() => {
  marlin.advance(0.05);
  core.tick(performance.now());
}, 50);

const server = Bun.serve({
  hostname: "localhost",
  port: Number(process.env.PORT ?? 8080),
  async fetch(request, self) {
    const { pathname, searchParams } = new URL(request.url);
    if (pathname === "/ws") {
      if (self.upgrade(request)) return undefined;
      return new Response("WebSocket only", { status: 400 });
    }
    if (pathname === "/upload" && request.method === "POST") {
      const name = searchParams.get("name") ?? "upload.gcode";
      const error = await core.upload(name, await request.bytes(), searchParams.has("print"));
      return new Response(error || "Uploaded", { status: error ? 409 : 200 });
    }
    if (/^\/+(api|plugin)\//.test(pathname)) {
      const { status, body } = await core.octoprint(request.method, pathname, await request.text());
      return new Response(body || null, { status });
    }
    if (pathname === "/networks")
      return Response.json({
        device: "marlink",
        networks: [
          { name: "Home", signal: 90, secure: true },
          { name: "Coffee shop", signal: 40, secure: false },
          { name: "Neighbour's router", signal: 20, secure: true },
        ],
      } satisfies Networks);
    if (pathname !== "/") return new Response("Not found", { status: 404 });
    // A new process for each build, so changes are never cached.
    const build = Bun.spawnSync(["bun", "web/build.ts"], { cwd: `${import.meta.dir}/..` });
    if (!build.success) return new Response(build.stderr.toString(), { status: 500 });
    return new Response(Bun.file(`${import.meta.dir}/../dist/index.html.gz`), {
      headers: { "Content-Type": "text/html", "Content-Encoding": "gzip" },
    });
  },
  websocket: {
    open(client) {
      clients.add(client);
      core.clientConnected();
    },
    message: (_, message) => core.client(String(message)),
    close: (client) => void clients.delete(client),
  },
});
console.log(`Marlink with a pretend printer: ${server.url}`);
