// Marlink for WiFi SD cards with an ESP8266, such as the BTT TF Cloud: they go into the printer's SD slot, and have no
// connection to Marlin. So this takes files, and nothing else: from the dashboard, slicers, and as a network drive.
#include <algorithm>
#include <optional>

#include "../../Configuration.h"
#include "../../core/generated/protocol.hpp"
#include "../../core/upload.hpp"
#include "../code_memory.hpp"
#include "../device.hpp"
#include "card.hpp"
#include "dav.hpp"

namespace {

using device::dashboards;
using device::MAX_DASHBOARDS;
using device::Part;
using marlink::Json;

marlink::State state;
bool filesWanted = false;
char (&buffer)[sizeof codeMemory.buffer] = codeMemory.buffer;

void sendText(WiFiClient &client, std::string_view text, Part part = Part::whole) {
  std::string frame;
  device::addFrame(frame, text, part);
  device::send(client, frame);
}

// Files from the dashboard and slicers go to the main folder, whatever folder they come with.
std::string cardName(std::string name) {
  name.erase(0, name.find_last_of("/\\") + 1);
  return card::allowed(name);
}

bool isGcode(std::string_view name) {
  const size_t dot = name.rfind('.');
  return dot != name.npos && dot + 1 < name.size() && (name[dot + 1] | 0x20) == 'g';
}

// ---- Dashboards ----

std::string stateMessage() {
  Json json;
  json.open('{');
  json.key("state");
  json.value(state);
  json.close('}');
  return json.str();
}

// The only place that tells the dashboards about a change. One that has not taken the message before gets the next one
// later: nobody waits for it, and nothing piles up in the RAM.
void publish() {
  static std::string published;
  static uint32_t version = 0, told[MAX_DASHBOARDS];
  std::string now = stateMessage();
  if (now != published) {
    published = std::move(now);
    version++;
  }
  for (size_t i = 0; i < MAX_DASHBOARDS; i++) {
    WiFiClient &client = dashboards[i];
    if (told[i] == version || !client.connected() || client.availableForWrite() < TCP_SND_BUF) continue;
    told[i] = version;
    sendText(client, published);
  }
}

// The list goes from the card to the dashboards in parts, so that it never has to fit into the RAM. Each part fills a packet
// or so: the network library takes the RAM of a whole one for every write, however short it is.
void sendFiles() {
  constexpr size_t PART = 1200;
  std::string text = R"({"files":[)";
  bool any = false, begun = false;
  const auto send = [&](bool last) {
    for (auto &client : dashboards)
      if (client.connected()) sendText(client, text, last ? (begun ? Part::last : Part::whole) : begun ? Part::middle : Part::first);
    begun = true;
    text.clear();
  };
  state.firmware = card::list("", [&](const card::Entry &entry) {
    if (entry.folder || !isGcode(entry.name)) return;
    marlink::File file;
    file.path = entry.name;
    file.name = entry.name;
    file.size = entry.size;
    Json json;
    if (std::exchange(any, true)) json.raw(",");
    file.write(json);
    text += json.str();
    if (text.size() > PART) send(false);
  });
  state.connected = state.firmware.empty();
  if (!any && !state.connected) return;
  text += "]}";
  send(true);
}

void onMessage(std::string_view text) {
  if (text == "files") {
    card::forget();  // somebody wants to see what is really there
    filesWanted = true;
  }
  if (state.setup && text.substr(0, 5) == "wifi ") {
    const size_t line = text.find('\n');
    if (line != text.npos) device::join(text.substr(5, line - 5), text.substr(line + 1));
  }
  if (text.substr(0, 7) == "remove ") {
    const std::string name = cardName(std::string(text.substr(7)));
    if (!name.empty() && !card::remove(name).empty()) card::forget();  // then reading the list says why
    filesWanted = true;
  }
}

void onDashboard(WiFiClient &client) {
  sendText(client, stateMessage());
  filesWanted = true;
}

// ---- Requests ----

// size: the bytes to receive, or a few more. 0: not known, then writing is slower.
template <class Read>
std::string save(const std::string &path, uint32_t size, Read read) {
  const std::string name = path.substr(path.find_last_of('/') + 1);
  if (name.empty()) return "The file has no name";
  struct Shown {
    const std::string &path;
    ~Shown() {
      state.job = {};
      filesWanted |= card::inMainFolder(path);
    }
  } const shown{path};
  // Fills a buffer as far as possible. Negative: the connection was lost.
  const auto fill = [&read](char *to, size_t count) {
    size_t have = 0;
    while (have < count) {
      const int got = read(to + have, count - have);
      if (got < 0) return -1;
      if (!got) break;
      have += got;
    }
    return int(have);
  };
  char start[marlink::Packing::HEADER];
  const int begun = fill(start, sizeof start);
  if (begun < 0) return "The connection was lost";
  // Unpacking costs this slow processor more time than the smaller upload saves.
  if (marlink::Packing::of({start, size_t(begun)}).compressor) return "This board takes only plain G-code: turn gcode-compress off";

  const card::Session session;
  if (!session.error().empty()) return session.error();
  card::Writer writer;
  if (!writer.open(path, size)) return writer.error();
  state.job.status = marlink::State::Job::Status::uploading;
  state.job.file = name;
  state.job.total = size;
  state.job.done = 0;

  // Whole sectors at even addresses: anything else goes to the card byte by byte.
  window = WINDOW_UPLOAD * TCP_MSS;
  spare = device::spareRam();
  memcpy(buffer, start, begun);
  uint32_t shownAt = 0;
  for (size_t have = begun;; have = 0) {
    const int got = fill(buffer + have, sizeof buffer - have);
    if (got < 0) return "The connection was lost";
    have += got;
    if (!have) break;
    if (!writer.write(reinterpret_cast<uint8_t *>(buffer), have)) return writer.error();
    state.job.done += have;
    if (millis() - shownAt > 250) {
      shownAt = millis();
      publish();
    }
  }
  return writer.finish() ? "" : writer.error();
}

void upload(Request &request) {
  device::receive(request, [](const std::string &name, uint32_t atMost, const bool &print, auto read) -> std::string {
    const std::string error = save(cardName(name), atMost, read);
    if (error.empty() && print) return "The file is on the SD card, but this board cannot start prints: start it at the printer";
    return error;
  });
}

void sendFile(Request &request, const std::string &path) {
  uint32_t left = 0;
  std::optional<SendAhead> ahead;
  const std::string error = card::read(path, buffer, sizeof buffer, [&](const uint8_t *data, size_t size, uint32_t total) {
    if (!ahead) {
      request.client.printf("HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: %u\r\n%s\r\n", total, request.connection());
      ahead.emplace(request.client);
      left = total;
    }
    left -= size;
    return ahead->write(data, size);
  });
  if (!ahead) {
    const char *failed = card::printerActive() ? "503 Service Unavailable" : "404 Not Found";
    return request.answer(error.empty() ? "200 OK" : failed, "text/plain", error);
  }
  if (left) request.kept = false;  // incomplete: only closing the connection tells the client
}

bool serve(Request &request) {
  const std::string &path = request.path;
  const bool get = request.method == "GET";
  const auto json = [&](const char *body) { request.answer("200 OK", "application/json", body); };
  if (dav::handles(request)) {
    const auto put = [&](const std::string &file, uint32_t size) {
      return save(file, size, [&request](char *to, size_t count) { return request.read(to, count); });
    };
    if (dav::serve(request, put, [&](const std::string &file) { sendFile(request, file); })) filesWanted = true;
    request.drain(buffer, sizeof buffer);
  } else if (request.method == "POST" && (path == "/upload" || path == "/api/files/local"))
    upload(request);
  // What slicers ask an OctoPrint before they send it a file.
  else if (get && path == "/api/version")
    json(R"({"api":"0.1","server":"1.10.0","text":"OctoPrint API of Marlink"})");
  else if (get && path == "/api/server")
    json(R"({"version":"1.10.0","safemode":null})");
  else
    return false;
  return true;
}

void describe(Json &json) {
  json.key("printerUsesCard");
  json.value(card::printerActive());
}

}  // namespace

void setup() {
  card::begin();
  state.version = marlink::VERSION;
  state.machine = "Marlink SD card";
  state.card = state.connected = true;  // the card is only looked at when somebody asks: the printer may need it now
  // Another name than that of the other versions: a printer can have both.
  state.setup = device::start({DEVICE_NAME "-sd", "Marlink for ESP8266 SD cards", 2, serve, onDashboard, onMessage, describe});
  device::announce("webdav", {"path", dav::ROOT});
}

void loop() {
  device::keepOnline();
  device::serveNext();
  device::readDashboards();
  // Without a dashboard nobody needs the list. Reading it would also replace the folder that a network drive looks at.
  if (std::exchange(filesWanted, false) && std::any_of(dashboards, dashboards + MAX_DASHBOARDS, [](WiFiClient &c) { return c.connected(); }))
    sendFiles();
  publish();
  device::restartIfWanted();
  delay(1);
}
