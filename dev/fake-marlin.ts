// A pretend printer: enough of Marlin's serial protocol to develop and test without a real one.
export class FakeMarlin {
  hotend = { current: 24, target: 0 };
  bed = { current: 23, target: 0 };
  files = [
    { path: "BENCHY~1.GCO", size: 4_200_000, name: "Benchy 0.2mm PLA.gcode" },
    { path: "PARTS/BRACK~1.GCO", size: 950_000, name: "Parts/Bracket v3 (x4).gcode" },
    { path: "CUBE.GCO", size: 310_000, name: "cube.gco" },
  ];
  readonly position = "X:10.00 Y:10.00 Z:0.00 E:0.00 Count X:800 Y:800 Z:0";
  #selected?: { path: string; size: number; name: string };
  #position = 0;
  #printing = false;

  constructor(private readonly write: (text: string) => void) {}

  #temperatures() {
    const show = (id: string, h: { current: number; target: number }) =>
      `${id}:${h.current.toFixed(2)} /${h.target.toFixed(2)}`;
    return `${show("T", this.hotend)} ${show("B", this.bed)} @:0 B@:0`;
  }

  receive(text: string) {
    for (const line of text.split("\n")) if (line.trim()) this.#command(line.trim());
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
    else if (code === "M115")
      out.push(
        "FIRMWARE_NAME:Marlin 2.1.3 (Dec 28 2026 10:00:00) SOURCE_CODE_URL:github.com/MarlinFirmware/Marlin PROTOCOL_VERSION:1.0 MACHINE_TYPE:Fake Printer KINEMATICS:Cartesian EXTRUDER_COUNT:1 UUID:0",
        "Cap:AUTOREPORT_TEMP:1",
      );
    else if (code === "M20")
      out.push(
        "Begin file list",
        ...this.files.map((f) => `${f.path} ${f.size} ${f.name}`),
        "End file list",
      );
    else if (code === "M23") {
      this.#selected = this.files.find((f) => f.path === argument);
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
      }
    } else if (code === "M25") this.#printing = false;
    else if (code === "M524") this.#finish();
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

  #finish() {
    this.#selected = undefined;
    this.#printing = false;
    this.#position = 0;
    this.hotend.target = this.bed.target = 0;
  }

  /** Let time pass. */
  advance(seconds: number) {
    for (const h of [this.hotend, this.bed]) {
      const goal = h.target || 23;
      const step = 6 * seconds;
      h.current += Math.max(-step, Math.min(step, goal - h.current));
    }
    if (this.#printing && this.#selected) {
      this.#position = Math.round(this.#position + 15_000 * seconds);
      if (this.#position >= this.#selected.size) {
        this.write("Done printing file\n");
        this.#finish();
      }
    }
  }
}
