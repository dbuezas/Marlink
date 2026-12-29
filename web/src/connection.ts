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

const [online, setOnline] = createSignal(false);
const [data, setData] = createStore<{ state?: State; files: PrinterFile[] }>({ files: [] });
const [log, setLog] = createSignal<readonly string[]>([]);
export { data, log, online };

let socket: WebSocket;

function connect() {
  const join = joinFiles();
  socket = new WebSocket(`ws://${location.host}/ws`);
  socket.onopen = () => setOnline(true);
  socket.onclose = () => {
    setOnline(false);
    setTimeout(connect, 1000);
  };
  socket.onmessage = (event) => {
    const message = JSON.parse(event.data as string) as Message;
    if ("state" in message) setData("state", reconcile(message.state, { key: "id" }));
    else if ("files" in message) {
      const files = join(message);
      if (files) setData("files", reconcile(files, { key: "path" }));
    } else setLog((lines) => [...lines.slice(1 - LOG_LINES), message.log]);
  };
}
connect();

export function send(command: Command, argument = "") {
  if (online()) socket.send(argument ? `${command} ${argument}` : command);
}
