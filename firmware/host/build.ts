import { mkdir } from "node:fs/promises";
import { $ } from "bun";

const root = `${import.meta.dir}/../..`;
await mkdir(`${root}/dist`, { recursive: true });
await $`c++ -std=c++17 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined ${root}/firmware/core/marlink.cpp ${root}/firmware/core/upload.cpp ${root}/firmware/core/text_upload.cpp ${root}/firmware/core/octoprint.cpp ${root}/firmware/host/main.cpp -o ${root}/dist/marlink-host`;
