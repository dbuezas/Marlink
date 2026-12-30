import "./style.css";
import { type JSX, Show } from "solid-js";
import { render } from "solid-js/web";
import { BedMap } from "./bed-map.tsx";
import { data, online, send } from "./connection.ts";
import { Controls } from "./controls.tsx";
import { Files } from "./files.tsx";
import { Halted, Job, Question } from "./job.tsx";
import { Settings } from "./settings.tsx";
import { Setup } from "./setup.tsx";
import { Temperatures } from "./temperatures.tsx";
import { Terminal } from "./terminal.tsx";
import { Update } from "./update.tsx";
import type { State } from "../../protocol/protocol.ts";

function status(state: State | undefined): string {
  if (!online() || !state) return "Connecting to Marlink…";
  if (state.card) return state.connected ? "WiFi SD card" : state.firmware;
  if (state.halted) return "The printer stopped";
  return state.connected ? state.firmware : `Looking for the printer at ${state.baud.rate} baud…`;
}

function Dashboard(props: { state: State }): JSX.Element {
  // A printer that stopped takes no commands either.
  const busy = () => props.state.job.status !== "none" || props.state.halted !== "";
  return (
    <main classList={{ stale: !online() || !props.state.connected }}>
      <Show when={props.state.halted}>
        <Halted reason={props.state.halted} />
      </Show>
      <Show when={props.state.question.buttons.length}>
        <Question question={props.state.question} />
      </Show>
      <Show when={props.state.card ? props.state.job.status !== "none" : !props.state.halted}>
        <Job
          job={props.state.job}
          card={props.state.card}
          question={props.state.question}
          last={props.state.last}
        />
      </Show>
      <Show when={!props.state.card}>
        <Temperatures heaters={props.state.heaters} busy={busy()} />
        <Controls disabled={!props.state.connected || busy()} />
        <BedMap disabled={!props.state.connected || busy()} />
      </Show>
      <Files files={data.files} busy={busy()} printable={!props.state.card} />
      <Show when={!props.state.card}>
        <Terminal />
        <Settings baud={props.state.baud} disabled={busy()} />
      </Show>
      <Update version={props.state.version} disabled={busy()} />
    </main>
  );
}

function App(): JSX.Element {
  return (
    <>
      <header>
        <div>
          <h1>{data.state?.machine || "Marlink"}</h1>
          <p>{status(data.state)}</p>
        </div>
        <Show when={data.state?.connected && !data.state.card && !data.state.setup}>
          <button class="danger" onClick={() => send("gcode", "M112")}>
            Emergency stop
          </button>
        </Show>
      </header>
      <Show when={data.state}>
        {(state) => (
          <Show when={!state().setup} fallback={<Setup />}>
            <Dashboard state={state()} />
          </Show>
        )}
      </Show>
    </>
  );
}

render(() => <App />, document.body);
