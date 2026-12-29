import { createSignal, For, type JSX, onMount, Show } from "solid-js";
import type { Networks } from "../../protocol/protocol.ts";
import { send } from "./connection.ts";

export function Setup(): JSX.Element {
  const [found, setFound] = createSignal<Networks>({ device: "marlink", networks: [] });
  const [name, setName] = createSignal("");
  const [visible, setVisible] = createSignal(false);
  const [joining, setJoining] = createSignal("");
  const chosen = () => found().networks.find((network) => network.name === name());
  onMount(async () => {
    const answer = (await (await fetch("/networks")).json()) as Networks;
    setFound(answer);
    setName(answer.networks[0]?.name ?? "");
  });
  const submit = (event: SubmitEvent & { currentTarget: HTMLFormElement }) => {
    event.preventDefault();
    const form = new FormData(event.currentTarget);
    const network = name() || (form.get("other") as string);
    send("wifi", `${network}\n${(form.get("password") as string | null) ?? ""}`);
    setJoining(network);
  };
  return (
    <main>
      <section class="wide">
        <Show
          when={!joining()}
          fallback={
            <>
              <h2>Joining {joining()}</h2>
              <p>Go back to your WiFi, and open http://{found().device}.local in a moment.</p>
              <p class="muted">
                Does the network {found().device} show up again? Then the password was wrong, or{" "}
                {joining()} is out of reach. Join it to try again.
              </p>
            </>
          }
        >
          <h2>Connect Marlink to your WiFi</h2>
          <form onSubmit={submit}>
            <select
              aria-label="Network"
              value={name()}
              onChange={(event) => setName(event.currentTarget.value)}
            >
              <For each={found().networks}>
                {(network) => (
                  <option value={network.name}>
                    {network.name} ({network.signal}%{network.secure ? "" : ", open"})
                  </option>
                )}
              </For>
              <option value="">Another network</option>
            </select>
            <Show when={!name()}>
              <input name="other" required maxLength={32} placeholder="Network name" />
            </Show>
            <Show when={chosen()?.secure ?? true}>
              <div class="row">
                <input
                  name="password"
                  type={visible() ? "text" : "password"}
                  autocapitalize="none"
                  autocorrect="off"
                  spellcheck={false}
                  maxLength={63}
                  placeholder="Password"
                />
                <button
                  type="button"
                  aria-label="Show the password"
                  aria-pressed={visible()}
                  onClick={() => setVisible(!visible())}
                >
                  {visible() ? "🙈" : "👁"}
                </button>
              </div>
            </Show>
            <button class="primary">Connect</button>
          </form>
        </Show>
      </section>
    </main>
  );
}
