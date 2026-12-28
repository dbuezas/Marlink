import { For, type JSX } from "solid-js";
import { baudRates, type State } from "../../protocol/protocol.ts";
import { send } from "./connection.ts";

export function Settings(props: { baud: State["baud"]; disabled: boolean }): JSX.Element {
  const current = () => (props.baud.automatic ? "auto" : String(props.baud.rate));
  const choose = (select: HTMLSelectElement) => {
    send("baud", select.value);
    select.value = current(); // what the firmware says, until it says something else
  };
  return (
    <section class="settings">
      <h2>Settings</h2>
      <label class="row">
        <span>Baud rate of the printer</span>
        <select
          value={current()}
          disabled={props.disabled}
          onChange={(event) => choose(event.currentTarget)}
        >
          <option value="auto">Auto{props.baud.automatic ? ` (${props.baud.rate})` : ""}</option>
          <For each={baudRates.toSorted((a, b) => a - b)}>
            {(rate) => <option value={rate}>{rate}</option>}
          </For>
        </select>
      </label>
    </section>
  );
}
