// Writes the C++ side of protocol.ts to firmware/core/generated/protocol.hpp.
import { mkdir } from "node:fs/promises";
import pkg from "../package.json";
import {
  baudRates,
  commands,
  type Field,
  type Fields,
  fileFields,
  networkFields,
  stateFields,
} from "./protocol.ts";

const pascal = (name: string) => name.charAt(0).toUpperCase() + name.slice(1);

function structOf(name: string, fields: Fields): string {
  const nested: string[] = [];
  const members: string[] = [];
  const writes: string[] = [];
  const type = (key: string, field: Field): string => {
    switch (field.kind) {
      case "text":
        return `Text<${field.max}>`;
      case "flag":
        return "bool";
      case "count":
        return "uint32_t";
      case "decimal":
        return "float";
      case "choice":
        nested.push(`enum class ${pascal(key)} : uint8_t { ${field.values.join(", ")} };`);
        return pascal(key);
      case "list": {
        const item = pascal(key).replace(/s$/, "");
        nested.push(structOf(item, field.item));
        return `List<${item}, ${field.max}>`;
      }
      case "group":
        nested.push(structOf(pascal(key), field.fields));
        return pascal(key);
    }
  };
  for (const [key, field] of Object.entries(fields)) {
    members.push(`${type(key, field)} ${key}{};`);
    writes.push(`json.key("${key}");`);
    if (field.kind === "choice") {
      const names = field.values.map((v) => `"${v}"`).join(", ");
      writes.push(
        `{ static const char *const names[] = {${names}}; json.value(names[int(${key})]); }`,
      );
    } else writes.push(`json.value(${key});`);
  }
  return [
    `struct ${name} {`,
    ...nested,
    ...members,
    "void write(Json &json) const {",
    "json.open('{');",
    ...writes,
    "json.close('}');",
    "}",
    "};",
  ].join("\n");
}

const output = `// Generated from protocol/protocol.ts. Do not edit.
#pragma once
#include "../json.hpp"

namespace marlink {
inline constexpr char VERSION[] = "${pkg.version}";
inline constexpr uint32_t BAUD_RATES[] = {${baudRates.join(", ")}};

${structOf("State", stateFields)}

${structOf("File", fileFields)}

${structOf("Network", networkFields)}

enum class Command : uint8_t { ${commands.join(", ")}, unknown };
inline Command commandNamed(std::string_view name) {
${commands.map((c) => `if (name == "${c}") return Command::${c};`).join("\n")}
return Command::unknown;
}
}  // namespace marlink
`;

const dir = `${import.meta.dir}/../firmware/core/generated`;
await mkdir(dir, { recursive: true });
const path = `${dir}/protocol.hpp`;
// Written only when it changed, so C++ builds stay incremental.
const old = Bun.file(path);
if (!(await old.exists()) || (await old.text()) !== output) await Bun.write(path, output);
