#include "octoprint.hpp"

#include <cstdlib>

#include "marlink.hpp"

namespace marlink {
namespace {

using Status = State::Job::Status;

// Marlink has no users: whoever reaches it may use it, so every program gets the same key.
constexpr char KEY[] = "marlink";
constexpr char KEY_REQUEST[] = "/plugin/appkeys/request";

// The value of a key in a small JSON object, quotes removed. Enough for OctoPrint's flat commands.
std::string_view valueOf(std::string_view json, std::string_view key) {
  const std::string quoted = "\"" + std::string(key) + "\"";
  constexpr char SPACE[] = " \t\r\n";
  size_t at = 0;
  for (;;) {  // the same word can also be a value: a key has a colon after it
    at = json.find(quoted, at);
    if (at == json.npos) return {};
    at = json.find_first_not_of(SPACE, at + quoted.size());
    if (at != json.npos && json[at] == ':') break;
  }
  at = json.find_first_not_of(SPACE, at + 1);
  if (at == json.npos) return {};
  const bool text = json[at] == '"';
  json.remove_prefix(at + text);
  return json.substr(0, json.find_first_of(text ? "\"" : ",} \t\r\n"));
}

// The names OctoPrint uses, which Home Assistant translates.
const char *textOf(const State &state) {
  if (!state.halted.empty()) return "Error";
  if (!state.connected) return "Offline";
  switch (state.job.status) {
    case Status::printing: return "Printing";
    case Status::paused: return "Paused";
    case Status::uploading: return "Sending file to SD";
    case Status::none: break;
  }
  return "Operational";
}

// T, T0: tool0. T1: tool1. B: bed. C: chamber.
std::string nameOf(std::string_view heater) {
  if (heater == "B") return "bed";
  if (heater == "C") return "chamber";
  return "tool" + std::string(heater.size() > 1 ? heater.substr(1) : "0");
}

template <class Value>
void add(Json &json, std::string_view key, const Value &value) {
  json.key(key);
  json.value(value);
}

template <class Value>
void addOrNull(Json &json, std::string_view key, bool known, const Value &value) {
  json.key(key);
  if (known)
    json.value(value);
  else
    json.raw("null");
}

std::string job(const State &state) {
  const auto &job = state.job;
  const bool any = job.status != Status::none;
  Json json;
  json.open('{');
  json.key("job");
  json.open('{');
  json.key("file");
  json.open('{');
  addOrNull(json, "name", any && !job.file.empty(), job.file);
  addOrNull(json, "origin", any, "sdcard");
  addOrNull(json, "size", any, job.total);
  json.close('}');
  addOrNull(json, "estimatedPrintTime", job.left > 0, job.elapsed + job.left);
  json.close('}');
  json.key("progress");
  json.open('{');
  addOrNull(json, "completion", any && job.total, job.total ? 100.0f * job.done / job.total : 0.0f);
  addOrNull(json, "filepos", any, job.done);
  addOrNull(json, "printTime", job.elapsed > 0, job.elapsed);
  addOrNull(json, "printTimeLeft", job.left > 0, job.left);
  json.close('}');
  add(json, "state", textOf(state));
  json.close('}');
  return json.str();
}

std::string printer(const State &state) {
  const auto status = state.job.status;
  const bool halted = !state.halted.empty();
  Json json;
  json.open('{');
  json.key("temperature");
  json.open('{');
  for (const auto &heater : state.heaters) {
    json.key(nameOf(heater.id));
    json.open('{');
    add(json, "actual", heater.current);
    add(json, "target", heater.target);
    add(json, "offset", uint32_t(0));
    json.close('}');
  }
  json.close('}');
  json.key("sd");
  json.open('{');
  add(json, "ready", true);
  json.close('}');
  json.key("state");
  json.open('{');
  add(json, "text", textOf(state));
  json.key("flags");
  json.open('{');
  add(json, "operational", !halted);
  add(json, "ready", !halted && status == Status::none);
  add(json, "error", halted);
  add(json, "printing", status == Status::printing);
  add(json, "paused", status == Status::paused);
  for (const auto never : {"pausing", "resuming", "cancelling", "finishing", "closedOrError"}) add(json, never, false);
  add(json, "sdReady", true);
  json.close('}');
  json.close('}');
  json.close('}');
  return json.str();
}

std::string settings(const std::string &id) {
  Json json;
  json.open('{');
  json.key("plugins");
  json.open('{');
  json.key("discovery");
  json.open('{');
  add(json, "upnpUuid", id);
  json.close('}');
  json.close('}');
  json.close('}');
  return json.str();
}

Response jobCommand(Marlink &core, std::string_view body) {
  const auto status = core.shown().job.status;
  const auto command = valueOf(body, "command"), action = valueOf(body, "action");
  const bool toggle = command == "pause" && (action.empty() || action == "toggle");
  if (command == "cancel" && status != Status::none)
    core.onClientMessage("cancel");
  else if (status == Status::printing && command == "pause" && (action == "pause" || toggle))
    core.onClientMessage("pause");
  else if (status == Status::paused && command == "pause" && (action == "resume" || toggle))
    core.onClientMessage("resume");
  else
    return {409, R"({"error":"Not possible now"})", ""};
  return {204, "", ""};
}

// {"command":"target","target":60} for the bed, {"command":"target","targets":{"tool0":210}} for tools
Response setTemperature(Marlink &core, bool bed, std::string_view body) {
  if (!core.shown().connected) return {409, R"({"error":"Printer is not operational"})", ""};
  if (valueOf(body, "command") != "target") return {400, R"({"error":"Unknown command"})", ""};
  bool any = false;
  const auto set = [&](const std::string &gcode, std::string_view degrees) {
    if (degrees.empty() || degrees.find_first_not_of("0123456789.") != degrees.npos) return;
    core.onClientMessage("gcode " + gcode + " S" + std::to_string(atoi(std::string(degrees).c_str())));
    any = true;
  };
  if (bed)
    set("M140", valueOf(body, "target"));
  else
    for (char tool = '0'; tool <= '7'; tool++) set(std::string("M104 T") + tool, valueOf(body, std::string("tool") + tool));
  return any ? Response{204, "", ""} : Response{400, R"({"error":"No temperature"})", ""};
}

}  // namespace

Response octoprint(Marlink &core, std::string_view method, std::string_view path, std::string_view body) {
  if (path.substr(0, 2) == "//") path.remove_prefix(1);  // Home Assistant asks for //api/printer/bed
  if (method == "GET") {
    if (path == "/api/version") return {200, R"({"api":"0.1","server":"1.10.0","text":"OctoPrint API of Marlink"})", ""};
    if (path == "/api/server") return {200, R"({"version":"1.10.0","safemode":null})", ""};
    if (path == "/api/settings") return {200, settings(core.deviceId()), ""};
    if (path == "/api/job") return {200, job(core.shown()), ""};
    if (path == "/api/printer") {
      const State &state = core.shown();
      if (!state.connected && state.halted.empty()) return {409, R"({"error":"Printer is not operational"})", ""};
      return {200, printer(state), ""};
    }
    if (path == "/plugin/appkeys/probe") return {204, "", ""};
    if (path == std::string(KEY_REQUEST) + "/" + KEY) return {200, std::string(R"({"api_key":")") + KEY + "\"}", ""};
  } else if (method == "POST") {
    if (path == KEY_REQUEST) return {201, "{}", std::string(KEY_REQUEST) + "/" + KEY};
    if (path == "/api/job") return jobCommand(core, body);
    if (path == "/api/printer/bed") return setTemperature(core, true, body);
    if (path == "/api/printer/tool") return setTemperature(core, false, body);
  }
  return {404, R"({"error":"Marlink does not have this part of OctoPrint"})", ""};
}

}  // namespace marlink
