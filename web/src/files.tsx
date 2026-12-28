import { createMemo, createSignal, For, type JSX, Show } from "solid-js";
import type { PrinterFile } from "../../protocol/protocol.ts";
import { Confirm } from "./confirm.tsx";
import { send, upload } from "./connection.ts";

const megabytes = (bytes: number) => `${(bytes / 1e6).toFixed(1)} MB`;

export function Files(props: {
  files: PrinterFile[];
  busy: boolean;
  printable: boolean;
}): JSX.Element {
  const [search, setSearch] = createSignal("");
  const found = createMemo(() => {
    const text = search().toLowerCase();
    return props.files.filter((file) => file.name.toLowerCase().includes(text));
  });
  let picker!: HTMLInputElement;
  const drop = (event: DragEvent) => {
    event.preventDefault();
    const [file] = event.dataTransfer?.files ?? [];
    if (file && !props.busy) void upload(file);
  };
  return (
    <section onDragOver={(event) => event.preventDefault()} onDrop={drop}>
      <div class="row">
        <h2>Files</h2>
        <span>
          <button onClick={() => send("files")}>Refresh</button>
          <button class="primary" disabled={props.busy} onClick={() => picker.click()}>
            Upload
          </button>
        </span>
        <input
          ref={picker}
          type="file"
          hidden
          accept=".gcode,.gco,.g"
          onChange={(event) => {
            const [file] = event.currentTarget.files ?? [];
            if (file) void upload(file);
            event.currentTarget.value = "";
          }}
        />
      </div>
      <input
        type="search"
        placeholder="Search"
        aria-label="Search files"
        onInput={(event) => setSearch(event.currentTarget.value)}
      />
      <ul>
        <For each={found()} fallback={<li class="muted">No files. Drop one here.</li>}>
          {(file) => (
            <li class="row">
              <span class="name" title={file.path}>
                {file.name} <small class="muted">{megabytes(file.size)}</small>
              </span>
              <Show
                when={props.printable}
                fallback={
                  <Confirm
                    question="Delete?"
                    disabled={props.busy}
                    onConfirm={() => send("remove", file.path)}
                  >
                    Delete
                  </Confirm>
                }
              >
                <Confirm
                  question="Start?"
                  disabled={props.busy}
                  onConfirm={() => send("print", file.path)}
                >
                  Print
                </Confirm>
              </Show>
            </li>
          )}
        </For>
      </ul>
    </section>
  );
}
