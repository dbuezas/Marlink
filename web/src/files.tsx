import { createMemo, createSignal, For, type JSX } from "solid-js";
import type { PrinterFile } from "../../protocol/protocol.ts";
import { Confirm } from "./confirm.tsx";
import { send } from "./connection.ts";

const megabytes = (bytes: number) => `${(bytes / 1e6).toFixed(1)} MB`;

export function Files(props: { files: PrinterFile[]; busy: boolean }): JSX.Element {
  const [search, setSearch] = createSignal("");
  const found = createMemo(() => {
    const text = search().toLowerCase();
    return props.files.filter((file) => file.name.toLowerCase().includes(text));
  });
  return (
    <section>
      <div class="row">
        <h2>Files</h2>
        <button onClick={() => send("files")}>Refresh</button>
      </div>
      <input
        type="search"
        placeholder="Search"
        aria-label="Search files"
        onInput={(event) => setSearch(event.currentTarget.value)}
      />
      <ul>
        <For each={found()} fallback={<li class="muted">No files</li>}>
          {(file) => (
            <li class="row">
              <span class="name" title={file.path}>
                {file.name} <small class="muted">{megabytes(file.size)}</small>
              </span>
              <Confirm
                question="Start?"
                disabled={props.busy}
                onConfirm={() => send("print", file.path)}
              >
                Print
              </Confirm>
            </li>
          )}
        </For>
      </ul>
    </section>
  );
}
