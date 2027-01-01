// A pretend printer: enough of Marlin's serial protocol to develop and test without a real one.

const height = (mm?: number) =>
  mm === undefined ? "=====" : `${mm < 0 ? "" : "+"}${mm.toFixed(3)}`;

export class FakeMarlin {
  hotend = { current: 24, target: 0 };
  bed = { current: 23, target: 0 };
  files = [
    { path: "BENCHY~1.GCO", size: 4_200_000, name: "Benchy 0.2mm PLA.gcode" },
    { path: "PARTS/BRACK~1.GCO", size: 950_000, name: "Parts/Bracket v3 (x4).gcode" },
    { path: "CUBE.GCO", size: 310_000, name: "cube.gco" },
  ];
  /** The contents of the files that were uploaded. */
  readonly contents = new Map<string, Uint8Array>();
  /** The version of the binary transfer, and what it unpacks. The official Marlin has 0.1.0 and heatshrink,8,4. */
  transfer = "0.2.0:compression:heatshrink,8,4";
  /** What the last OPEN said about compression: its flags. */
  packing = 0;
  /** For tests: return false to lose a packet, or true to damage it. */
  disturb: (packet: Uint8Array) => boolean | undefined = () => undefined;
  /**
   * With PARK_HEAD_ON_PAUSE, M25 parks the head and is not over until somebody answers: M108, or with
   * HOST_PROMPT_SUPPORT the buttons of two questions, as my printer asks them.
   */
  parks: "" | "silently" | "asking" = "";
  /** HOST_ACTION_COMMANDS: it says when it pauses and goes on. */
  hostActions = true;
  binaryTransfer = true;
  /** M155 works. */
  autoReport = true;
  /** Seconds between reports of the temperatures, 0: none. */
  reportEvery = 0;
  #reportedAt = 0;
  #clock = 0;
  /** Print speed in percent. */
  speed = 100;
  /** The most data in one packet of the binary transfer. */
  packetSize = 4096;
  /** Marlin then acts on M524 at once, and never answers it. */
  emergencyParser = false;
  disk: "" | "broken" | "full" = "";
  /** The write of the last packet fails, and Marlin says so only after it got the one that ends the file. */
  failsLate = false;
  /** Why it refuses the files, when the disk is "broken". */
  refusal = "";
  /** The size of the serial receive buffer, which is emptied a few lines at a time. 0: no limit. */
  rxBuffer = 0;
  mostWaiting = 0;
  #rx = "";
  #lastNumber = 0;
  #text?: { name: string; lines: string[] };
  /** Prints start with waiting for the temperature, like those of a slicer. */
  heatsFirst = false;
  #wait?: {
    says: () => string;
    every: number;
    over: () => boolean;
    after: () => void;
    spoke: number;
    /** What ends it, and what happens then. */
    answers: Record<string, () => void>;
  };
  #backlog: string[] = [];
  /** For tests: what arrives of a text. */
  disturbText: (text: string) => string = (text) => text;
  /** The heights of the bed by row, from the front. Empty: not measured. */
  mesh: (number | undefined)[][] = [];
  /** Seconds in which commands get lost: Marlin empties its queue when a print is cancelled. */
  #deaf = 0;
  #halted = false;
  #binary = false;
  #sync = 0;
  #open?: { name: string; chunks: Uint8Array[] };
  readonly position = "X:10.00 Y:10.00 Z:0.00 E:0.00 Count X:800 Y:800 Z:0";
  #selected?: { path: string; size: number; name: string };
  #position = 0;
  #printing = false;

  constructor(private readonly write: (text: string) => void) {}

  #save(name: string, content: Uint8Array) {
    this.contents.set(name, content);
    this.files = this.files.filter((f) => f.name !== name);
    this.files.push({ path: `UPLOA~${this.contents.size}.GCO`, size: content.length, name });
  }

  get isPrinting() {
    return this.#printing && !this.#wait;
  }

  #temperatures() {
    const show = (id: string, h: { current: number; target: number }) =>
      `${id}:${h.current.toFixed(2)} /${h.target.toFixed(2)}`;
    return `${show("T", this.hotend)} ${show("B", this.bed)} @:0 B@:0`;
  }

  /** A packet of the binary file transfer (Marlin: feature/binary_stream.h). */
  packet(data: Uint8Array) {
    if (!this.#binary || this.#halted) return;
    const disturbed = this.disturb(data);
    if (disturbed === false) return;
    if (disturbed) data = data.with(10, data[10]! ^ 1);
    const view = new DataView(data.buffer, data.byteOffset);
    const checksum = (end: number) => {
      let low = 0;
      let high = 0;
      for (const byte of data.subarray(2, end)) {
        low = (low + byte) % 255;
        high = (high + low) % 255;
      }
      return low | (high << 8);
    };
    const [sync, type, size] = [data[2]!, data[3]!, view.getUint16(4, true)];
    if (view.getUint16(0) !== 0xadb5 || view.getUint16(6, true) !== checksum(6))
      throw new Error("Bad packet header");
    const isSync = type === 1;
    if (isSync) return this.write(`ss${this.#sync},${this.packetSize},0.1.0\n`);
    if (sync !== this.#sync) {
      if (sync === (this.#sync + 255) % 256) this.write(`ok${sync}\n`); // had it: the "ok" was lost
      return;
    }
    if (size && view.getUint16(8 + size, true) !== checksum(8 + size))
      return this.write(`echo:Packet(${sync}) payload corrupt\nrs${sync}\n`);
    this.#sync = (sync + 1) % 256;
    this.write(`ok${sync}\n`);
    const payload = data.slice(8, 8 + size);
    if (type === 0x02) this.#binary = false;
    else if (type === 0x10) this.write(`PFT:version:${this.transfer}\n`);
    else if (type === 0x11) {
      if (payload.at(-1)) return this.write("PFT:fail\n");
      const name = new TextDecoder().decode(payload.subarray(2, payload.indexOf(0, 2)));
      this.packing = payload[1]!;
      if (this.#printing) return this.write("PFT:busy\n");
      this.write(`echo:Now fresh file: ${name}\n`);
      if (this.disk === "broken")
        return this.write(`${this.refusal && `echo:Binary transfer: ${this.refusal}\n`}PFT:fail\n`);
      if (/[|<>^+=?/[\];:,*"\\]/.test(name)) return this.write("PFT:fail\n"); // like Marlin's parsePath()
      this.#open = { name, chunks: [] };
      this.write("PFT:success\n");
    } else if (type === 0x13 && this.disk === "full") this.write("PFT:ioerror\n");
    else if (type === 0x13) this.#open?.chunks.push(payload);
    else if (type === 0x14) {
      // Marlin deletes the file it selected last, also when no transfer is open. After a listing that is the last one.
      if (!this.#open) this.contents.delete(this.files.pop()?.name ?? "");
      this.#open = undefined;
      this.write("PFT:success\n");
    } else if (type === 0x12 && this.#open) {
      const { name, chunks } = this.#open;
      const content = new Uint8Array(Buffer.concat(chunks));
      this.#save(name, content);
      this.#open = undefined;
      this.write(`${this.failsLate ? "PFT:ioerror\n" : ""}PFT:success\n`);
    }
  }

  receive(text: string) {
    if (this.#binary || this.#halted || this.#deaf > 0) return;
    text = this.disturbText(text);
    if (!this.rxBuffer) return this.#receiveAll(text);
    // Like the real one: what does not fit is lost.
    this.#rx += text;
    this.mostWaiting = Math.max(this.mostWaiting, this.#rx.length);
    this.#rx = this.#rx.slice(0, this.rxBuffer - 1);
  }

  /** G-code while a file is written with M28 is saved. A line with a number needs the right one, and a checksum. */
  #numberedLine(line: string) {
    const match = /^N(\d+) (.*)\*(\d+)$/.exec(line);
    const number = Number(match?.[1]);
    const resend = (error: string) => {
      this.#rx = "";
      this.write(
        `Error:${error}, Last Line: ${this.#lastNumber}\nResend: ${this.#lastNumber + 1}\nok\n`,
      );
    };
    if (!match)
      return line.startsWith("N") || this.#text ? resend("No Checksum with line number") : line;
    let checksum = 0;
    for (const c of line.slice(0, line.lastIndexOf("*"))) checksum ^= c.charCodeAt(0);
    if (checksum !== Number(match[3])) return resend("checksum mismatch");
    if (!match[2]!.startsWith("M110") && number !== this.#lastNumber + 1)
      return resend("Line Number is not Last Line Number+1");
    this.#lastNumber = number;
    return match[2];
  }

  #receiveAll(text: string) {
    for (const line of text.split("\n")) if (line.trim()) this.#receiveLine(line.trim());
  }

  #receiveLine(raw: string) {
    const line = this.#numberedLine(raw);
    if (line === undefined) return;
    if (this.#text && !/M29(?!\d)/.test(line)) {
      this.#text.lines.push(line);
      return this.write("ok\n");
    }
    if (!this.#wait) return this.#command(line);
    this.#backlog.push(line);
    const after = this.#wait.answers[line];
    if (after) this.#endWait(after);
  }

  /** Marlin answers nothing else until this wait is over, it only says that it waits. */
  #startWait(says: () => string, every: number, over: () => boolean, after: () => void) {
    this.#wait = { says, every, over, after, spoke: 0, answers: { M108: after } };
  }

  #waitForUser(answers: Record<string, () => void>) {
    this.#startWait(
      () => "echo:busy: paused for user",
      2,
      () => false,
      () => {},
    );
    this.#wait!.answers = answers;
  }

  /** The buttons, and what each does. */
  #ask(question: string, buttons: Record<string, () => void>) {
    this.write(`//action:prompt_end\n//action:prompt_begin ${question}\n`);
    for (const button of Object.keys(buttons)) this.write(`//action:prompt_button ${button}\n`);
    this.#waitForUser(
      Object.fromEntries(
        Object.values(buttons).map((after, i) => [
          `M876 S${i}`,
          () => {
            this.write("//action:prompt_end\n");
            after();
          },
        ]),
      ),
    );
    this.write("//action:prompt_show\n");
  }

  /** The filament ran out, and the sensor sees no new one: then Marlin offers no "Continue". */
  runOut() {
    this.#printing = false;
    this.write("//action:paused\n");
    this.#ask("Paused", {
      PurgeMore: () => this.runOut(),
      DisableRunout: () => {
        this.#printing = true;
        this.write("//action:resumed\n");
      },
    });
  }

  /** A heater does not work: Marlin says why, and then nothing any more until somebody restarts it. */
  halt() {
    this.write(
      "Error:Heating failed, system stopped! Heater_ID: E0\nError:Printer halted. kill() called!\n",
    );
    this.#finish();
    this.#halted = true;
  }

  restart() {
    this.#halted = this.#binary = false;
    this.#open = this.#text = undefined;
    this.#wait = undefined;
    this.reportEvery = 0;
    this.#finish();
    this.write("start\n");
  }

  /** A line of the file: M73 with the slicer's minutes left. */
  timeLeft(percent: number, minutes: number) {
    this.write(`echo: M73 Progress: ${percent}%; Time left: ${minutes}m;\n`);
  }

  /** Somebody answers at the printer: the question just ends, without a word. */
  answerOnScreen() {
    this.#endWait(() => {});
  }

  #endWait(after = this.#wait!.after) {
    this.#wait = undefined;
    after();
    while (!this.#wait && this.#backlog.length) this.#command(this.#backlog.shift()!);
  }

  #command(line: string) {
    const [code, ...rest] = line.split(" ");
    const argument = rest.join(" ");
    const target = Number(/S(\d+)/.exec(argument)?.[1] ?? 0);
    const out: string[] = [];
    let ok = "ok";
    if (code === "M114") out.push(this.position);
    else if (code === "M105") ok = `ok ${this.#temperatures()}`;
    else if (code === "M104") this.hotend.target = target;
    else if (code === "M140") this.bed.target = target;
    else if (code === "M220") {
      if (argument) this.speed = target;
      else out.push(`FR:${this.speed}%`);
    } else if (code === "M115")
      out.push(
        "FIRMWARE_NAME:Marlin 2.1.3 (Dec 28 2026 10:00:00) SOURCE_CODE_URL:github.com/MarlinFirmware/Marlin PROTOCOL_VERSION:1.0 MACHINE_TYPE:Fake Printer KINEMATICS:Cartesian EXTRUDER_COUNT:1 UUID:0",
        `Cap:AUTOREPORT_TEMP:${Number(this.autoReport)}`,
        `Cap:BINARY_FILE_TRANSFER:${Number(this.binaryTransfer)}`,
        "Cap:LFN_WRITE:1",
      );
    else if (line === "M420 V")
      out.push(
        ...(this.mesh.length
          ? [
              "Bilinear Leveling Grid:",
              this.mesh[0]!.map((_, x) => `      ${x}`).join(""),
              ...this.mesh.map((row, y) => ` ${y}${row.map((mm) => ` ${height(mm)}`).join("")}`),
            ]
          : ["echo:Invalid mesh."]),
        "echo:Bed Leveling OFF",
      );
    else if (line === "M28 B1") {
      this.#binary = true;
      this.#sync = 0;
      out.push("echo:Switching to Binary Protocol");
    } else if (code === "M28") {
      if (this.disk === "broken") out.push(`open failed, File: ${argument}.`);
      else {
        this.#text = { name: argument, lines: [] };
        out.push(`Writing to file: ${argument}`);
      }
    } else if (code === "M29") {
      if (this.#text) {
        const content = new TextEncoder().encode(this.#text.lines.map((l) => `${l}\r\n`).join(""));
        this.#save(this.#text.name, content);
        this.#text = undefined;
        out.push("Done saving file.");
      }
    } else if (code === "M30") {
      // Like Marlin's: the open file is closed first, and with it a print.
      this.#finish();
      this.files = this.files.filter((f) => f.name !== argument && f.path !== argument);
      this.contents.delete(argument);
      out.push(`File deleted:${argument}`);
    } else if (code === "M20")
      out.push(
        "Begin file list",
        ...this.files.map((f) => `${f.path} ${f.size} ${f.name}`),
        "End file list",
      );
    else if (code === "M23") {
      this.#selected = this.files.find((f) => f.path === argument || f.name === argument);
      this.#position = 0;
      out.push(
        ...(this.#selected
          ? [`File opened: ${argument} Size: ${this.#selected.size}`, "File selected"]
          : [`open failed, File: ${argument}.`]),
      );
    } else if (code === "M24") {
      if (this.#selected) {
        this.#printing = true;
        this.hotend.target = 210;
        this.bed.target = 60;
        if (this.heatsFirst)
          this.#startWait(
            () => ` ${this.#temperatures()} W:?`,
            1,
            () => this.hotend.current >= 210,
            () => {},
          );
      }
    } else if (code === "M155") this.reportEvery = target;
    else if (code === "G28") {
      const end = this.#clock + 20;
      return this.#startWait(
        () => "echo:busy: processing",
        2,
        () => this.#clock >= end,
        () => this.write("ok\n"),
      );
    } else if (code === "M25") {
      this.#printing = false;
      if (this.parks) {
        const action = (name: string) => this.hostActions && this.write(`//action:${name}\n`);
        action("paused");
        this.write("echo:Send M108 to resume\n");
        const resume = () => {
          this.#printing = true;
          action("resumed");
          this.write("ok\n");
        };
        if (this.parks === "silently") return this.#waitForUser({ M108: resume });
        const purged = () => this.#ask("Paused", { PurgeMore: purged, Continue: resume });
        return this.#ask("Nozzle Parked", { Continue: purged });
      }
    } else if (code === "M524") {
      this.#finish();
      this.#deaf = 0.1;
      if (this.emergencyParser) return;
    } else if (code === "M31") out.push("echo:Print time: 1h 2m 3s");
    else if (line === "M27 C")
      out.push(
        this.#selected
          ? `Current file: ${this.#selected.path} ${this.#selected.name}`
          : "Current file: (no file)",
      );
    else if (code === "M27")
      out.push(
        this.#selected && (this.#printing || this.#position)
          ? `SD printing byte ${this.#position}/${this.#selected.size}`
          : "Not SD printing",
      );
    else if (!/^[GMT]\d/.test(line)) out.push(`echo:Unknown command: "${line}"`);
    this.write([...out, ok].map((l) => `${l}\n`).join(""));
  }

  cancelOnScreen() {
    this.#deaf = 1.5;
    this.#finish();
  }

  #finish() {
    this.#selected = undefined;
    this.#printing = false;
    this.#position = 0;
    this.hotend.target = this.bed.target = 0;
  }

  /** Let time pass. */
  advance(seconds: number) {
    if (this.#halted) return;
    this.#deaf -= seconds;
    this.#clock += seconds;
    if (this.reportEvery && this.#clock - this.#reportedAt >= this.reportEvery) {
      this.#reportedAt = this.#clock;
      this.write(` ${this.#temperatures()}\n`);
    }
    for (let i = 0; i < 4 && this.#rx.includes("\n"); i++) {
      const end = this.#rx.indexOf("\n") + 1;
      const line = this.#rx.slice(0, end);
      this.#rx = this.#rx.slice(end);
      this.#receiveAll(line);
    }
    if (this.#wait) {
      this.#wait.spoke += seconds;
      if (this.#wait.spoke >= this.#wait.every) {
        this.#wait.spoke = 0;
        this.write(`${this.#wait.says()}\n`);
      }
      if (this.#wait?.over()) this.#endWait();
    }
    for (const h of [this.hotend, this.bed]) {
      const goal = h.target || 23;
      const step = 6 * seconds;
      h.current += Math.max(-step, Math.min(step, goal - h.current));
    }
    if (this.#printing && this.#selected && !this.#wait) {
      this.#position = Math.round(this.#position + 15_000 * seconds);
      if (this.#position >= this.#selected.size) {
        this.write("Done printing file\n");
        this.#finish();
      }
    }
  }
}
