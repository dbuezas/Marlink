import { createSignal, type JSX, Show } from "solid-js";
import { send } from "./connection.ts";

export function Setup(): JSX.Element {
  const [sent, setSent] = createSignal(false);
  const submit = (event: SubmitEvent & { currentTarget: HTMLFormElement }) => {
    event.preventDefault();
    const form = new FormData(event.currentTarget);
    send("wifi", `${form.get("name") as string}\n${form.get("password") as string}`);
    setSent(true);
  };
  return (
    <main>
      <section class="wide">
        <Show
          when={!sent()}
          fallback={<p>Joining your WiFi. Go back to it and open http://marlink.local</p>}
        >
          <h2>Connect Marlink to your WiFi</h2>
          <form onSubmit={submit}>
            <input name="name" required maxLength={32} placeholder="Network name" />
            <input name="password" type="password" maxLength={63} placeholder="Password" />
            <button class="primary">Connect</button>
          </form>
        </Show>
      </section>
    </main>
  );
}
