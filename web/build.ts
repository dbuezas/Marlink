// Bundles the web UI into one gzipped HTML file, which the firmware carries inside its own binary.
import { mkdir } from "node:fs/promises";
import { transformAsync } from "@babel/core";
import type { BunPlugin } from "bun";

const BUDGET = 50 * 1024; // so that it fits ESP8266 modules with 1 MB of flash

const solid: BunPlugin = {
  name: "solid",
  setup(build) {
    build.onLoad({ filter: /\/web\/src\/.*\.tsx$/ }, async ({ path }) => {
      const result = await transformAsync(await Bun.file(path).text(), {
        filename: path,
        presets: ["babel-preset-solid", "@babel/preset-typescript"],
        parserOpts: { plugins: ["jsx"] },
        babelrc: false,
        configFile: false,
      });
      return { contents: result?.code ?? "", loader: "js" };
    });
  },
};

export async function buildWeb(): Promise<string> {
  const src = `${import.meta.dir}/src`;
  const { outputs } = await Bun.build({
    entrypoints: [`${src}/main.tsx`],
    target: "browser",
    minify: true,
    conditions: ["browser", "production"],
    define: { "process.env.NODE_ENV": '"production"' },
    plugins: [solid],
  });
  const part = async (extension: string) =>
    (await outputs.find((o) => o.path.endsWith(extension))?.text()) ?? "";
  const script = (await part(".js")).replaceAll("</script", "<\\/script");
  const style = await part(".css");
  const html = await Bun.file(`${src}/index.html`).text();
  return html
    .replace("<!-- style -->", () => `<style>${style}</style>`)
    .replace("<!-- script -->", () => `<script type="module">${script}</script>`);
}

if (import.meta.main) {
  const zipped = Bun.gzipSync(await buildWeb(), { level: 9 });
  const dist = `${import.meta.dir}/../dist`;
  await mkdir(dist, { recursive: true });
  await Bun.write(`${dist}/index.html.gz`, zipped);
  console.log(`Web UI: ${(zipped.length / 1024).toFixed(1)} KB of ${BUDGET / 1024} KB`);
  if (zipped.length > BUDGET) throw new Error("The web UI is over its size budget");
}
