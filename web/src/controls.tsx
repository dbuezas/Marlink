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
        <div class="steps" role="group" aria-label="Distance in mm">
          <For each={STEPS}>
            {(mm) => (
              <button
                classList={{ primary: step() === mm }}
                aria-pressed={step() === mm}
                onClick={() => setStep(mm)}
              >
                {mm} mm
              </button>
            )}
          </For>
        </div>
        <div class="pad">
          <Move axis="Y" sign="">
            Y+
          </Move>
          <Move axis="X" sign="-">
            X−
          </Move>
          <button class="home" onClick={() => send("gcode", "G28")}>
            Home all
          </button>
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
          <For each={["X", "Y", "Z"]}>
            {(axis) => <button onClick={() => send("gcode", `G28 ${axis}`)}>Home {axis}</button>}
          </For>
        </div>
        <label class="row">
          <span>Speed of these moves</span>
          <select value={speed()} onChange={(event) => setSpeed(Number(event.currentTarget.value))}>
            <For each={SPEEDS}>{(mm) => <option value={mm}>{mm} mm/s</option>}</For>
          </select>
        </label>
        <div class="steps">
          <Move axis="E" sign="-">
            Retract
          </Move>
          <Move axis="E" sign="">
            Extrude
          </Move>
          <button onClick={() => send("gcode", "M84")}>Motors off</button>
        </div>
      </fieldset>
    </section>
  );
}
