import { escape, unescape } from "../dev/core.ts";

/** What the core answers to one line: a letter and its data, see firmware/host/main.cpp. */
export async function ask(type: string, data: string): Promise<string> {
  const child = Bun.spawn([`${import.meta.dir}/../dist/marlink-host`], {
    stdin: "pipe",
    stdout: "pipe",
  });
  child.stdin.write(`${type}${escape(data)}\n`);
  await child.stdin.end();
  const lines = (await new Response(child.stdout).text()).split("\n");
  return unescape(lines.find((answer) => answer[0] === type)?.slice(1) ?? "");
}
