import { For, type JSX, Show } from "solid-js";
import type { State } from "../../protocol/protocol.ts";
import { Confirm } from "./confirm.tsx";
import { send } from "./connection.ts";

const NAMES = {
  none: "",
  printing: "Printing",
  paused: "Paused",
  uploading: "Uploading to the SD card",
} satisfies Record<State["job"]["status"], string>;

const RESULTS = {
  none: "",
  finished: "finished",
  cancelled: "was cancelled",
  failed: "failed",
} satisfies Record<State["last"]["result"], string>;

const SPEEDS = [25, 50, 75, 100, 125, 150, 200, 300];

function duration(seconds: number): string {
  const minutes = Math.max(1, Math.round(seconds / 60));
  return minutes < 60 ? `${minutes} min` : `${Math.floor(minutes / 60)} h ${minutes % 60} min`;
}

const ANSWERS: Record<string, string> = {
  PurgeMore: "Purge more",
  DisableRunout: "Turn off the filament sensor and continue",
};

/** Marlin does nothing any more, for example because a heater did not work. */
export function Halted(props: { reason: string }): JSX.Element {
  return (
    <section class="wide">
      <h2 class="problem">The printer stopped: {props.reason}</h2>
      <p>Find out why before you turn it off and on again, or press its reset button.</p>
    </section>
  );
}

function Last(props: { last: State["last"] }): JSX.Element {
  return (
    <Show when={props.last.result !== "none"}>
      <p class="muted">
        {props.last.file || "The last print"} {RESULTS[props.last.result]}
        <Show when={props.last.elapsed > 0}> after {duration(props.last.elapsed)}</Show>
      </p>
    </Show>
  );
}

/** What Marlin asks, with the buttons it offers. */
export function Question(props: { question: State["question"] }): JSX.Element {
  return (
    <section class="wide">
      <h2>{props.question.text || "The printer waits for you"}</h2>
      <div class="answers">
        <For each={props.question.buttons}>
          {({ name }) => (
            <button
              classList={{ primary: name === "Continue" }}
              onClick={() => send("answer", name)}
            >
              {ANSWERS[name] ?? name}
            </button>
          )}
        </For>
      </div>
    </section>
  );
}

export function Job(props: {
  job: State["job"];
  card: boolean;
  question: State["question"];
  last: State["last"];
}): JSX.Element {
  const percent = () => (props.job.total ? (100 * props.job.done) / props.job.total : 0);
  // It cannot answer a question that has no "Continue".
  const canResume = () => {
    const { buttons } = props.question;
    return !buttons.length || buttons.some(({ name }) => name === "Continue");
  };
  return (
    <section class="wide">
      <Show
        when={props.job.status !== "none"}
        fallback={
          <>
            <h2>Ready. Pick a file to print.</h2>
            <Last last={props.last} />
          </>
        }
      >
        <div class="row">
          <h2>{props.job.file || "Printing"}</h2>
          <strong>{percent().toFixed(1)}%</strong>
        </div>
        <progress max="100" value={percent()} />
        <div class="row">
          <span class="muted">
            {NAMES[props.job.status]}
            <Show when={props.job.left > 0}>, {duration(props.job.left)} left</Show>
          </span>
          <span>
            <Show when={props.job.speed > 0}>
              <select
                aria-label="Print speed"
                value={props.job.speed}
                onChange={({ currentTarget: select }) => {
                  send("gcode", `M220 S${select.value}`);
                  select.value = String(props.job.speed); // what the printer says, until it says something else
                }}
              >
                <For each={[...new Set([...SPEEDS, props.job.speed])].toSorted((a, b) => a - b)}>
                  {(speed) => (
                    <option value={speed} selected={speed === props.job.speed}>
                      Speed {speed}%
                    </option>
                  )}
                </For>
              </select>
            </Show>
            <Show when={props.job.status === "printing"}>
              <button onClick={() => send("pause")}>Pause</button>
            </Show>
            <Show when={props.job.status === "paused" && canResume()}>
              <button class="primary" onClick={() => send("resume")}>
                Resume
              </button>
            </Show>
            <Show when={!props.card}>
              <Confirm question="Really cancel?" onConfirm={() => send("cancel")}>
                Cancel
              </Confirm>
            </Show>
          </span>
        </div>
      </Show>
    </section>
  );
}
