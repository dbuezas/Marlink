import { afterEach } from "bun:test";
import { type BaudSettings, startCore } from "../dev/core.ts";
import { FakeMarlin } from "../dev/fake-marlin.ts";
import { joinFiles, type Message, type PrinterFile, type State } from "../protocol/protocol.ts";

let running: ReturnType<typeof startCore> | undefined;
afterEach(() => running?.stop());

/** The core with a pretend printer and a clock that only moves when told to. */
export function setUp({
  on = true,
  setup = false,
  baud = { fixed: 0, last: 0 },
  printerBaud = 0, // 0: any
} = {}) {
  const seen = {
    state: undefined as State | undefined,
    files: undefined as PrinterFile[] | undefined,
    fileParts: [] as number[], // the length of each message
    log: [] as string[],
    sent: [] as string[],
    baudRates: [] as number[],
    keptBaud: undefined as BaudSettings | undefined,
    wifi: undefined as [string, string] | undefined,
  };
  const join = joinFiles();
  const printer = {
    on,
    spiPackets: 0,
    spiWorks: true,
    marlin: new FakeMarlin((text) => c.serial(text)),
  };
  const heard = () => printer.on && (!printerBaud || seen.baudRates.at(-1) === printerBaud);
  const c = startCore(
    {
      serial(data) {
        seen.sent.push(data.trim());
        if (heard()) printer.marlin.receive(data);
      },
      broadcast(json) {
        const message = JSON.parse(json) as Message;
        if ("state" in message) seen.state = message.state;
        else if ("files" in message) {
          seen.files = join(message) ?? seen.files;
          seen.fileParts.push(json.length);
        } else seen.log.push(message.log);
      },
      packet: (data, spi) => {
        if (spi) printer.spiPackets++;
        if (heard() && (!spi || printer.spiWorks)) printer.marlin.packet(data);
      },
      baudRate: (rate) => seen.baudRates.push(rate),
      keepBaud: (kept) => (seen.keptBaud = kept),
      wifi: (...settings) => (seen.wifi = settings),
    },
    { setup, baud },
  );
  running = c;
  let now = 0;
  /** Let time pass until the condition holds. */
  async function until(condition: () => unknown, limitSeconds = 60) {
    const end = now + limitSeconds * 1000;
    while (!condition()) {
      if (now > end) throw new Error(`Not within ${limitSeconds} s: ${condition}`);
      now += 100;
      if (printer.on) printer.marlin.advance(0.1);
      c.tick(now);
      // Its answer comes after everything it had to say before. Without waiting for that, a busy computer makes the
      // simulated clock run ahead of the core, which then takes the printer for a silent one.
      await c.octoprint("GET", "/api/version", "");
    }
  }
  return { core: c, seen, printer, until };
}

/** Uploads while time passes. Returns the error, empty when all went well. */
export async function upload(
  t: ReturnType<typeof setUp>,
  name: string,
  data: Uint8Array,
  print = false,
) {
  await t.until(() => t.seen.files && t.seen.state?.job.status === "none");
  let result: string | undefined;
  void t.core.upload(name, data, print).then((error) => (result = error));
  await t.until(() => result !== undefined, 300);
  return result;
}
