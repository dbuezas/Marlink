import { createSignal, For, type JSX } from "solid-js";
import { send } from "./connection.ts";

const STEPS = [0.1, 1, 10, 50];
/** mm/min. Marlin lowers what is too fast for the printer. */
const SPEED = { X: 6000, Y: 6000, Z: 600, E: 300 };

export function Controls(props: { disabled: boolean }): JSX.Element {
  const [step, setStep] = createSignal(10);
  const Move = (button: { axis: keyof typeof SPEED; sign: "" | "-"; children: JSX.Element }) => (
    <button
      class={`${button.axis}${button.sign && "-"}`}
      onClick={() =>
        send("gcode", `G91\nG1 ${button.axis}${button.sign}${step()} F${SPEED[button.axis]}\nG90`)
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
            Home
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
