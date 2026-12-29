import { createSignal, type JSX, onMount, Show } from "solid-js";
import { Confirm } from "./confirm.tsx";
import { isNewer } from "./versions.ts";

// Browsers may ask GitHub for the newest release, but not download its files. So each release also puts them in a branch.
const NEWEST = "https://api.github.com/repos/dbuezas/marlink/releases/latest";
/** What an ESP8266 calls itself, and its files. They cannot go back to the version before. */
const NO_WAY_BACK: Record<string, string> = {
  "Marlink for ESP8266 modules": "esp8266-module",
  "Marlink for ESP8266 SD cards": "btt-tf-cloud",
};
const FILES = "https://raw.githubusercontent.com/dbuezas/marlink/firmware-files";

export function Update(props: { version: string; disabled: boolean }): JSX.Element {
  const [board, setBoard] = createSignal("");
  const [newest, setNewest] = createSignal("");
  const [file, setFile] = createSignal<File>();
  const [message, setMessage] = createSignal("");
  const [working, setWorking] = createSignal(false);
  let picker!: HTMLInputElement;
  const goesBack = () => !(board() in NO_WAY_BACK);
  const boardName = () => NO_WAY_BACK[board()] ?? board();
  onMount(async () => {
    const answer = await fetch("/device").catch(() => undefined);
    if (answer?.ok) setBoard(((await answer.json()) as { board: string }).board);
  });

  const work = async (first: string, steps: () => Promise<string>) => {
    setWorking(true);
    setMessage(first);
    setMessage(await steps().catch((error: unknown) => String((error as Error).message ?? error)));
    setWorking(false);
  };
  const check = () =>
    work("Asking GitHub…", async () => {
      const answer = await fetch(NEWEST);
      if (!answer.ok) return "GitHub does not answer now. Try again later.";
      const version = ((await answer.json()) as { tag_name: string }).tag_name.replace(/^v/, "");
      setNewest(isNewer(version, props.version) ? version : "");
      return newest() ? `Version ${version} is there.` : "This is the newest version.";
    });
  const install = async (firmware: Blob) => {
    setMessage("Installing. Do not turn the printer off…");
    const answer = await fetch("/update", { method: "POST", body: firmware });
    if (!answer.ok) return `Not installed: ${await answer.text()}`;
    setNewest("");
    setFile(undefined);
    setMessage("Restarting…");
    for (let i = 0; i < 30; i++) {
      await new Promise((resolve) => setTimeout(resolve, 2000));
      const back = await fetch("/device", { signal: AbortSignal.timeout(2000) }).catch(
        () => undefined,
      );
      if (back?.ok) {
        location.reload(); // the new firmware brings its own page
        return "Installed.";
      }
    }
    return "Marlink does not answer. It may need some minutes to go back to the version before.";
  };
  const download = () =>
    work("Downloading…", async () => {
      const name = `marlink-${boardName()}${goesBack() ? "-update" : ""}.bin`;
      const answer = await fetch(`${FILES}/${newest()}/${name}`);
      if (!answer.ok)
        return `${name} is not there. Download it from the release, and choose it here.`;
      return install(await answer.blob());
    });

  const off = () => props.disabled || working() || !board();
  return (
    <section class="settings">
      <h2>Update</h2>
      <p class="muted">
        Version {props.version}
        <Show when={board()}> for {boardName()}</Show>
      </p>
      <div class="answers">
        <button disabled={working()} onClick={() => void check()}>
          Look for a new one
        </button>
        <button disabled={off()} onClick={() => picker.click()}>
          Choose a file
        </button>
        <Show when={newest()}>
          <Confirm
            question="Install now?"
            class="primary"
            disabled={off()}
            onConfirm={() => void download()}
          >
            Install {newest()}
          </Confirm>
        </Show>
        <Show when={file()}>
          {(chosen) => (
            <Confirm
              question="Install now?"
              class="primary"
              disabled={off()}
              onConfirm={() => void work("", () => install(chosen()))}
            >
              Install {chosen().name}
            </Confirm>
          )}
        </Show>
      </div>
      <input
        ref={picker}
        type="file"
        hidden
        accept=".bin"
        onChange={(event) => {
          setFile(event.currentTarget.files?.[0]);
          event.currentTarget.value = "";
        }}
      />
      <Show when={message()}>
        <p role="status">{message()}</p>
      </Show>
      <Show when={(newest() || file()) && !goesBack()}>
        <p class="problem">This board cannot go back by itself after a bad update.</p>
      </Show>
    </section>
  );
}
