import { For, type JSX, Show } from "solid-js";
import type { State } from "../../protocol/protocol.ts";
import { send } from "./connection.ts";

type Heater = State["heaters"][number];

const NAMES: Record<string, string> = { T: "Nozzle", B: "Bed", C: "Chamber" };
const nameOf = (id: string) => NAMES[id] ?? `Nozzle ${Number(id.slice(1)) + 1}`;

/** The G-code that sets a heater, or nothing for a sensor I cannot set. */
function setTarget(id: string, degrees: number): string | undefined {
  if (id === "B") return `M140 S${degrees}`;
  if (id === "C") return `M141 S${degrees}`;
  if (id === "T") return `M104 S${degrees}`;
  return /^T\d$/.test(id) ? `M104 ${id} S${degrees}` : undefined;
}

export function Temperatures(props: { heaters: Heater[]; busy: boolean }): JSX.Element {
  const change = ({ id, target }: Heater, input: HTMLInputElement) => {
    const gcode = setTarget(id, Math.max(0, Math.round(input.valueAsNumber || 0)));
    input.value = String(target); // what the printer says, until it says something else
    if (gcode) send("gcode", gcode);
    input.blur();
  };
  const coolDown = () => {
    const off = props.heaters.map(({ id }) => setTarget(id, 0)).filter(Boolean);
    send("gcode", off.join("\n"));
  };
  return (
    <section>
      <div class="row">
        <h2>Temperatures</h2>
        <Show when={!props.busy && props.heaters.some(({ target }) => target > 0)}>
          <button onClick={coolDown}>Cool down</button>
        </Show>
      </div>
      <For each={props.heaters}>
        {(heater) => (
          <label class="row heater" classList={{ on: heater.target > 0 }}>
            <span>{nameOf(heater.id)}</span>
            <span>
              <strong>{heater.current.toFixed(1)}</strong> /{" "}
              <input
                type="number"
                min="0"
                aria-label={`${nameOf(heater.id)} target`}
                value={heater.target}
                onChange={(event) => change(heater, event.currentTarget)}
              />{" "}
              °C
            </span>
          </label>
        )}
      </For>
    </section>
  );
}
