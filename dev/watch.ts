// What a real Marlink says, on the command line: bun dev/watch.ts <address> [seconds] [command...]
// For example: bun dev/watch.ts marlink.local 5 "gcode M27"
import { joinFiles, type Message } from "../protocol/protocol.ts";

const [address = "marlink.local", seconds = "10", ...commands] = process.argv.slice(2);
const join = joinFiles();
const start = performance.now();
const socket = new WebSocket(`ws://${address}/ws`);
socket.onopen = () => commands.forEach((command) => socket.send(command));
socket.onclose = () => console.log("closed");
socket.onmessage = (event) => {
  const message = JSON.parse(String(event.data)) as Message;
  const time = ((performance.now() - start) / 1000).toFixed(2).padStart(7);
  if ("log" in message) console.log(time, message.log);
  else if ("files" in message) {
    const files = join(message);
    if (files) console.log(time, `${files.length} files`);
  } else console.log(time, JSON.stringify(message.state));
};
setTimeout(() => process.exit(), Number(seconds) * 1000);
