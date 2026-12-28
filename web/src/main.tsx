import "./style.css";
import { type JSX, Show } from "solid-js";
import { render } from "solid-js/web";
import { data, online, send } from "./connection.ts";
import { Controls } from "./controls.tsx";
import { Files } from "./files.tsx";
import { Job } from "./job.tsx";
import { Settings } from "./settings.tsx";
import { Setup } from "./setup.tsx";
import { Temperatures } from "./temperatures.tsx";
import { Terminal } from "./terminal.tsx";
import type { State } from "../../protocol/protocol.ts";

function status(state: State | undefined): string {
  if (!online() || !state) return "Connecting to Marlink…";
  return state.connected ? state.firmware : `Looking for the printer at ${state.baud.rate} baud…`;
}

function Dashboard(props: { state: State }): JSX.Element {
  return (
    <main classList={{ stale: !online() || !props.state.connected }}>
      <Job job={props.state.job} />
      <Temperatures heaters={props.state.heaters} busy={props.state.job.status !== "none"} />
      <Controls disabled={!props.state.connected || props.state.job.status !== "none"} />
      <Files files={data.files} busy={props.state.job.status !== "none"} />
      <Terminal />
      <Settings baud={props.state.baud} disabled={props.state.job.status !== "none"} />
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
        <Show when={data.state?.connected}>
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
