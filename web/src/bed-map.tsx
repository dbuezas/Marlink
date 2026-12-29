import { createMemo, For, type JSX, Show } from "solid-js";
import { type Bed, bedOf } from "./bed.ts";
import { log, send } from "./connection.ts";

const signed = (mm: number) => `${mm < 0 ? "−" : "+"}${Math.abs(mm).toFixed(2)}`;

function Heights(props: { bed: Bed }): JSX.Element {
  const heights = () => props.bed.flat().filter((mm) => mm !== undefined);
  const high = () => Math.max(...heights());
  const low = () => Math.min(...heights());
  // The strongest color is for the point furthest from 0, but a bed that is this flat stays pale.
  const most = () => Math.max(0.1, high(), -low());
  const color = (mm: number) =>
    `color-mix(in oklab, var(--${mm < 0 ? "low" : "high"}) ${Math.round((60 * Math.abs(mm)) / most())}%, var(--level))`;
  return (
    <Show when={heights().length}>
      <table class="bed">
        <caption class="muted">Height in mm, seen from above. The front is at the bottom.</caption>
        <tbody>
          <For each={props.bed.toReversed()}>
            {(row) => (
              <tr>
                <For each={row}>
                  {(mm) => (
                    <td style={mm === undefined ? {} : { background: color(mm) }}>
                      {mm === undefined ? "–" : signed(mm)}
                    </td>
                  )}
                </For>
              </tr>
            )}
          </For>
        </tbody>
      </table>
      <p>
        From {signed(low())} to {signed(high())} mm: a difference of {(high() - low()).toFixed(2)}{" "}
        mm
      </p>
    </Show>
  );
}

/** What Marlin measured with G29. */
export function BedMap(props: { disabled: boolean }): JSX.Element {
  // The terminal forgets its oldest lines, the map stays.
  const bed = createMemo<Bed | "none" | undefined>((before) => bedOf(log()) ?? before);
  const measured = () => {
    const now = bed();
    return now === "none" ? undefined : now;
  };
  return (
    <section>
      <div class="row">
        <h2>Bed</h2>
        <button disabled={props.disabled} onClick={() => send("gcode", "M420 V")}>
          Show heights
        </button>
      </div>
      <Show when={measured()}>{(now) => <Heights bed={now()} />}</Show>
      <Show when={bed() === "none"}>
        <p class="muted">Not measured yet. G29 does it.</p>
      </Show>
    </section>
  );
}
