import { createMemo, createSignal, For, type JSX, Show } from "solid-js";
import type { PrinterFile } from "../../protocol/protocol.ts";
import { Confirm } from "./confirm.tsx";
import { send } from "./connection.ts";
import { dropped, problem, queue, upload } from "./uploads.ts";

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
  // More files can join the ones on their way, but not a print.
  const closed = () => props.busy && !queue().length;
  const drop = async (event: DragEvent) => {
    event.preventDefault();
    if (event.dataTransfer && !closed()) void upload(await dropped(event.dataTransfer));
  };
  return (
    <section onDragOver={(event) => event.preventDefault()} onDrop={(event) => void drop(event)}>
      <div class="row">
        <h2>Files</h2>
        <span>
          <button onClick={() => send("files")}>Refresh</button>
          <button class="primary" disabled={closed()} onClick={() => picker.click()}>
            Upload
          </button>
        </span>
        <input
          ref={picker}
          type="file"
          hidden
          multiple
          accept=".gcode,.gco,.g"
          onChange={(event) => {
            void upload([...(event.currentTarget.files ?? [])]);
            event.currentTarget.value = "";
          }}
        />
      </div>
      <Show when={queue().length > 1}>
        <p class="muted">{queue().length - 1} more waiting</p>
      </Show>
      <Show when={problem()}>
        <p class="problem">{problem()}</p>
      </Show>
      <input
        type="search"
        placeholder="Search"
        aria-label="Search files"
        onInput={(event) => setSearch(event.currentTarget.value)}
      />
      <ul>
        <For
          each={found()}
          fallback={<li class="muted">No files. Drop some here, or a folder.</li>}
        >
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
