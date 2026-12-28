// Files on their way to the SD card, one after the other: the printer takes only one at a time.
import { createSignal } from "solid-js";

const GCODE = /^[^.].*\.(gcode|gco|g)$/i; // no hidden files: macOS adds a "._part.gcode" to every part.gcode

/** The first one is being sent. */
const [queue, setQueue] = createSignal<readonly File[]>([]);
const [problem, setProblem] = createSignal("");
export { problem, queue };

/** Empty: the file is on the card. */
async function send(file: File): Promise<string> {
  try {
    const response = await fetch(`/upload?name=${encodeURIComponent(file.name)}`, {
      method: "POST",
      body: file,
    });
    if (response.ok) return "";
    const text = await response.text();
    return text.startsWith("{") ? (JSON.parse(text) as { error: string }).error : text;
  } catch {
    return "The connection was lost";
  }
}

/** Adds the G-code files among these. The first failure, also a cancelled upload, ends the whole queue. */
export async function upload(files: readonly File[]) {
  const running = queue().length > 0;
  const names = new Set(queue().map((file) => file.name));
  const added = files.filter((file) => {
    const wanted = GCODE.test(file.name) && !names.has(file.name);
    if (wanted) names.add(file.name);
    return wanted;
  });
  const same = files.filter((file) => GCODE.test(file.name)).length - added.length;
  setProblem(
    same
      ? `Skipped ${same} with the same name as another one`
      : added.length
        ? ""
        : "There are no G-code files in there",
  );
  setQueue([...queue(), ...added]);
  if (running) return;
  for (let file = queue()[0]; file; file = queue()[0]) {
    const error = await send(file);
    if (error) {
      const others = queue().length - 1;
      setProblem(`${file.name}: ${error}${others ? `. ${others} more not uploaded` : ""}`);
      setQueue([]);
    } else setQueue(queue().slice(1));
  }
}

async function filesIn(entry: FileSystemEntry): Promise<File[]> {
  if (entry.isFile)
    return [
      await new Promise<File>((done, fail) => (entry as FileSystemFileEntry).file(done, fail)),
    ];
  const reader = (entry as FileSystemDirectoryEntry).createReader();
  const files: File[] = [];
  for (;;) {
    // Only up to 100 at a time.
    const some = await new Promise<FileSystemEntry[]>((done, fail) =>
      reader.readEntries(done, fail),
    );
    if (!some.length) return files;
    for (const inside of some) files.push(...(await filesIn(inside)));
  }
}

/** What somebody dropped: files, and folders with everything inside them. */
export async function dropped(data: DataTransfer): Promise<File[]> {
  // The browser forgets the items once this function waits for something.
  const entries = [...data.items].flatMap((item) => item.webkitGetAsEntry() ?? []);
  return (await Promise.all(entries.map(filesIn))).flat();
}
