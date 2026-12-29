// The only definition of what the firmware and the web UI say to each other.
// TypeScript types are inferred from it; generate.ts writes the C++ side.

const text = <const N extends number>(max: N) => ({ kind: "text", max }) as const;
const flag = { kind: "flag" } as const;
const count = { kind: "count" } as const;
const decimal = { kind: "decimal" } as const;
const choice = <const T extends readonly string[]>(...values: T) =>
  ({ kind: "choice", values }) as const;
const list = <const T extends Fields>(max: number, item: T) =>
  ({ kind: "list", max, item }) as const;
const group = <const T extends Fields>(fields: T) => ({ kind: "group", fields }) as const;

export type Field =
  | { readonly kind: "text"; readonly max: number }
  | { readonly kind: "flag" | "count" | "decimal" }
  | { readonly kind: "choice"; readonly values: readonly string[] }
  | { readonly kind: "list"; readonly max: number; readonly item: Fields }
  | { readonly kind: "group"; readonly fields: Fields };
export interface Fields {
  readonly [name: string]: Field;
}

type Value<F> = F extends { kind: "text" }
  ? string
  : F extends { kind: "flag" }
    ? boolean
    : F extends { kind: "count" | "decimal" }
      ? number
      : F extends { kind: "choice"; values: readonly (infer V)[] }
        ? V
        : F extends { kind: "list"; item: infer I }
          ? Values<I>[]
          : F extends { kind: "group"; fields: infer G }
            ? Values<G>
            : never;
type Values<T> = { -readonly [K in keyof T]: Value<T[K]> };

/** Marlink looks for the printer in this order, and people can choose one of them. */
export const baudRates = [
  115200, 250000, 500000, 1000000, 2000000, 3000000, 4000000, 5000000, 8000000, 57600,
] as const;

/** Everything the UI shows about the printer. Always sent whole, never as changes. */
export const stateFields = {
  version: text(24),
  /** No WiFi network configured yet: the UI shows only the WiFi form. */
  setup: flag,
  /** A WiFi SD card: it has files and nothing else. Then `connected` is about the card, `firmware` what is wrong. */
  card: flag,
  connected: flag,
  machine: text(48),
  firmware: text(80),
  /** The one in use now, and whether Marlink found it or somebody chose it. */
  baud: group({ rate: count, automatic: flag }),
  heaters: list(8, { id: text(4), current: decimal, target: decimal }),
  job: group({
    status: choice("none", "printing", "paused", "uploading"),
    file: text(128),
    done: count,
    total: count,
    /** Seconds of printing so far, without pauses, and a guess of the seconds left. 0: not known. */
    elapsed: count,
    left: count,
    /** Print speed in percent, as set with M220 or at the printer. 0: not known. */
    speed: count,
  }),
  /** Why Marlin halted, in its own words. It does nothing any more until it is restarted. */
  halted: text(100),
  /** The last print that Marlink saw end. */
  last: group({
    file: text(128),
    result: choice("none", "finished", "cancelled", "failed"),
    /** Seconds, without pauses. 0: not known. */
    elapsed: count,
  }),
  /** Marlin waits until somebody answers this (its HOST_PROMPT_SUPPORT), here or at the printer. No buttons: no question. */
  question: group({ text: text(64), buttons: list(4, { name: text(32) }) }),
} as const satisfies Fields;

export const fileFields = {
  /** What Marlin opens (8.3 names). */
  path: text(128),
  /** What people read. */
  name: text(128),
  size: count,
} as const satisfies Fields;

/** A WiFi network in reach, for the first setup: GET /networks. */
export const networkFields = {
  name: text(32),
  /** In percent. */
  signal: count,
  /** It asks for a password. */
  secure: flag,
} as const satisfies Fields;

/** UI to firmware, as text: the command, a space, its argument. */
export const commands = [
  "gcode", // lines of G-code
  "print", // a file's path
  "pause",
  "resume",
  "cancel",
  "answer", // the name of a button of the question
  "remove", // a file's path. Not during a print
  "files", // read the file list again
  "wifi", // network name, newline, password
  "baud", // one of baudRates, or "auto"
] as const;

export type State = Values<typeof stateFields>;
export type PrinterFile = Values<typeof fileFields>;
/** The answer to GET /networks, the strongest first. The device is also the name of its own network. */
export type Networks = { device: string; networks: Values<typeof networkFields>[] };
export type Command = (typeof commands)[number];
/** The list of files, or a part of it: those from number `from` on, of `total`. Without the two it is all of them. */
export type FilesMessage = { files: PrinterFile[]; from?: number; total?: number };
/** Firmware to UI, as JSON: exactly one of `state`, `files` and `log`. */
export type Message = { state: State } | FilesMessage | { log: string };

/** Puts the parts of the file list together. Returns the list once it is complete. */
export function joinFiles() {
  let have: PrinterFile[] = [];
  return ({ files, from = 0, total = files.length }: FilesMessage) => {
    if (from === 0) have = [];
    // A part is missing, or this client came in the middle: the whole list is sent again for every new client.
    if (from !== have.length) return undefined;
    have = [...have, ...files];
    return have.length === total ? have : undefined;
  };
}
