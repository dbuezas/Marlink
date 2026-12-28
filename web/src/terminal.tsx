import { createEffect, For, type JSX } from "solid-js";
import { log, send } from "./connection.ts";

export function Terminal(): JSX.Element {
  let output!: HTMLPreElement;
  createEffect(() => {
    log();
    output.scrollTop = output.scrollHeight;
  });
  const submit = (event: SubmitEvent & { currentTarget: HTMLFormElement }) => {
    event.preventDefault();
    const input = event.currentTarget.elements.namedItem("gcode") as HTMLInputElement;
    if (input.value.trim()) send("gcode", input.value);
    input.value = "";
  };
  return (
    <section class="wide">
      <h2>Terminal</h2>
      <pre ref={output}>
        <For each={log()}>{(line) => <div classList={{ sent: line[0] === ">" }}>{line}</div>}</For>
      </pre>
      <form class="row" onSubmit={submit}>
        <input name="gcode" placeholder="G-code" aria-label="G-code" autocomplete="off" />
        <button>Send</button>
      </form>
    </section>
  );
}
