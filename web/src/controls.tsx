import { createSignal, For, type JSX } from "solid-js";
import { send } from "./connection.ts";

const STEPS = [0.1, 1, 10, 50];
const SPEEDS = [10, 25, 50, 100, 150, 200];
/** mm/s, never faster than this. Marlin also lowers what is too fast for the printer. */
const LIMIT = { X: Infinity, Y: Infinity, Z: 10, E: 5 };

export function Controls(props: { disabled: boolean }): JSX.Element {
  const [step, setStep] = createSignal(10);
  const [speed, setSpeed] = createSignal(100);
  const Move = (button: { axis: keyof typeof LIMIT; sign: "" | "-"; children: JSX.Element }) => (
    <button
      class={`${button.axis}${button.sign && "-"}`}
      onClick={() =>
        send(
          "gcode",
          `G91\nG1 ${button.axis}${button.sign}${step()} F${60 * Math.min(speed(), LIMIT[button.axis])}\nG90`,
        )
      }
    >
      {button.children}
    </button>
  );
  return (
    <section class="tall">
      <h2>Controls</h2>
      <fieldset disabled={props.disabled}>
        <label class="row">
          <span>Distance</span>
          <select value={step()} onChange={(event) => setStep(Number(event.currentTarget.value))}>
            <For each={STEPS}>{(mm) => <option value={mm}>{mm} mm</option>}</For>
          </select>
        </label>
        <label class="row">
          <span>Speed</span>
          <select value={speed()} onChange={(event) => setSpeed(Number(event.currentTarget.value))}>
            <For each={SPEEDS}>{(mm) => <option value={mm}>{mm} mm/s</option>}</For>
          </select>
        </label>
        <div class="pad">
          <Move axis="Y" sign="">
            Y+
          </Move>
          <Move axis="X" sign="-">
            X−
          </Move>
          <Move axis="X" sign="">
            X+
          </Move>
          <Move axis="Y" sign="-">
            Y−
          </Move>
          <Move axis="Z" sign="">
            Z+
          </Move>
          <Move axis="Z" sign="-">
            Z−
          </Move>
        </div>
        <div class="steps">
          <button onClick={() => send("gcode", "G28")}>Home all</button>
          <For each={["X", "Y", "Z"]}>
            {(axis) => <button onClick={() => send("gcode", `G28 ${axis}`)}>Home {axis}</button>}
          </For>
        </div>
        <div class="steps">
          <Move axis="E" sign="-">
            Retract {step()} mm
          </Move>
          <Move axis="E" sign="">
            Extrude {step()} mm
          </Move>
          <button onClick={() => send("gcode", "M84")}>Motors off</button>
        </div>
      </fieldset>
    </section>
  );
}
