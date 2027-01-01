// The one connection to the firmware, and the only place that writes what comes from it.
// The firmware owns the truth. Commands never change these values here: the next state does.
import { createSignal } from "solid-js";
import { createStore, reconcile } from "solid-js/store";
import {
  type Command,
  joinFiles,
  type Message,
  type PrinterFile,
  type State,
} from "../../protocol/protocol.ts";

const LOG_LINES = 500;
const QUIET_MS = 10_000;

const [online, setOnline] = createSignal(false);
const [data, setData] = createStore<{ state?: State; files: PrinterFile[] }>({ files: [] });
const [log, setLog] = createSignal<readonly string[]>([]);
export { data, log, online };

let socket: WebSocket;
let heardAt = 0;

function connect() {
  const join = joinFiles();
  socket = new WebSocket(`ws://${location.host}/ws`);
  socket.onopen = () => setOnline(true);
  socket.onclose = () => {
    setOnline(false);
    setTimeout(connect, 1000);
  };
  socket.onmessage = (event) => {
    heardAt = Date.now();
    const message = JSON.parse(event.data as string) as Message;
    if ("state" in message) setData("state", reconcile(message.state, { key: "id" }));
    else if ("files" in message) {
      const files = join(message);
      if (files) setData("files", reconcile(files, { key: "path" }));
    } else setLog((lines) => [...lines.slice(1 - LOG_LINES), message.log]);
  };
}
connect();

// A board that loses power says no goodbye, and the browser may not notice for minutes. So when it is quiet, ask it. If it
// started again, the empty message makes it refuse the old connection, which closes it.
setInterval(() => {
  if (!online() || Date.now() - heardAt < QUIET_MS) return;
  const asked = socket;
  asked.send("");
  fetch("/device", { signal: AbortSignal.timeout(QUIET_MS) }).catch(() => {
    if (Date.now() - heardAt >= QUIET_MS) asked.close(); // else it only was busy
  });
}, QUIET_MS);

export function send(command: Command, argument = "") {
  if (online()) socket.send(argument ? `${command} ${argument}` : command);
}
