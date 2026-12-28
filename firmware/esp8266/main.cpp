// Marlink for WiFi SD cards with an ESP8266, such as the BTT TF Cloud: they go into the printer's SD slot, and have no
// connection to Marlin. So this takes files, and nothing else.
#include <ESP8266WiFi.h>
#include <ESP8266mDNS.h>
#include <Hash.h>
#include <Updater.h>
#include <base64.h>
#include <lwip/priv/tcp_priv.h>

#include <algorithm>
#include <memory>

#include "../Configuration.h"
#include "../core/generated/page.hpp"
#include "../core/generated/protocol.hpp"
#include "../core/multipart.hpp"
#include "card.hpp"
#include "unpack.hpp"

// Another name than that of the ESP32 version: a printer can have both.
#define CARD_NAME DEVICE_NAME "-sd"

namespace {

using marlink::Json;
constexpr uint32_t PATIENCE_MS = 5000;
constexpr size_t MAX_HEADERS = 2048, MAX_MESSAGE = 512, MAX_DASHBOARDS = 4;
constexpr int LED = 2;
// Another firmware does not have this in it. Kept in RAM, so that it is in the file exactly once more than here.
constexpr char MARK[] = "Marlink for ESP8266 SD cards";

WiFiServer server(80);
WiFiClient dashboards[MAX_DASHBOARDS];
marlink::State state;
bool restartWanted = false, filesWanted = false;
// The one buffer for whatever moves data: only one request is served at a time.
alignas(4) char buffer[4096];

// ---- Network ----

// In packets. The library's 4 allow 0.5 MB/s, with the usual 10 ms of WiFi delay, and 20 more than twice that. A window
// takes RAM only while data waits, but then 1.6 KB per packet. 20 leave some 10 KB free, so only plain uploads get them:
// unpacking needs the RAM, and an update writes to the flash so slowly that data always waits.
constexpr uint32_t WINDOW = 8, WINDOW_PLAIN = 20;
uint32_t window = WINDOW * TCP_MSS;
void widen(WiFiClient &client, bool wide = true) {
  for (tcp_pcb *pcb = tcp_active_pcbs; pcb; pcb = pcb->next) {
    if (pcb->local_port != client.localPort() || pcb->remote_port != client.remotePort() ||
        ip_addr_get_ip4_u32(&pcb->remote_ip) != uint32_t(client.remoteIP()))
      continue;
    // Closing with another window than the library's looks to it like data that nobody read: it would reset the connection.
    const uint32_t waiting = client.available();
    pcb->rcv_wnd = wide ? window - std::min(waiting, window) : TCP_WND;
    if (!wide) return;
    const uint32_t announced = pcb->rcv_ann_right_edge - pcb->rcv_nxt;
    if (pcb->rcv_wnd >= announced + 2 * TCP_MSS || (!waiting && announced < window / 2)) {
      pcb->rcv_ann_wnd = pcb->rcv_wnd;
      tcp_ack_now(pcb);
      tcp_output(pcb);
    }
    return;
  }
}

struct Request {
  WiFiClient client;
  std::string method, path, query, headers;
  uint32_t left = 0;  // bytes of the body still to come

  std::string header(std::string_view name) const {
    for (size_t at = headers.find("\r\n"); at != headers.npos; at = headers.find("\r\n", at + 2)) {
      if (strncasecmp(headers.c_str() + at + 2, name.data(), name.size()) || headers[at + 2 + name.size()] != ':') continue;
      size_t from = at + 3 + name.size();
      while (headers[from] == ' ') from++;
      return headers.substr(from, headers.find("\r\n", from) - from);
    }
    return "";
  }

  std::string value(const std::string &key) const {
    size_t at = ("&" + query).find("&" + key + "=");
    if (at == query.npos) return "";
    at += key.size() + 1;
    std::string decoded;
    for (; at < query.size() && query[at] != '&'; at++)
      if (query[at] == '%' && at + 2 < query.size()) {
        decoded += char(strtol(query.substr(at + 1, 2).c_str(), nullptr, 16));
        at += 2;
      } else
        decoded += query[at] == '+' ? ' ' : query[at];
    return decoded;
  }

  // Up to size bytes of the body. 0: its end, negative: the connection was lost.
  int read(char *to, size_t size) {
    if (!left) return 0;
    for (const uint32_t since = millis(); !client.available(); yield()) {
      if (!client.connected() || millis() - since > PATIENCE_MS) return -1;
      widen(client);
    }
    const int got = client.read(reinterpret_cast<uint8_t *>(to), std::min<size_t>(size, left));
    if (got > 0) left -= got;
    widen(client);
    return got;
  }

  void answer(const char *status, const char *type, std::string_view body, const char *more = "") {
    std::string head = "HTTP/1.1 " + std::string(status) + "\r\nContent-Type: " + type + "\r\nContent-Length: " +
                       std::to_string(body.size()) + "\r\nConnection: close\r\n" + more + "\r\n";
    client.write(head.data(), head.size());
    for (size_t at = 0; at < body.size();) {  // from flash, in pieces that RAM can hold
      char piece[1024];
      const size_t count = std::min(sizeof piece, body.size() - at);
      memcpy_P(piece, body.data() + at, count);
      if (client.write(piece, count) != count) return;
      at += count;
    }
  }
};

// Browsers let any web site send requests to any address, and say which site it was. Programs like curl do not.
bool foreign(const Request &request) {
  const std::string origin = request.header("Origin");
  return !origin.empty() && origin != "http://" + request.header("Host");
}

// FAT does not take these characters.
std::string cardName(std::string name) {
  name.erase(0, name.find_last_of("/\\") + 1);
  for (char &c : name)
    if (uint8_t(c) < 0x20 || c == 0x7F || strchr("|<>^+=?/[];:,*\"\\", c)) c = '_';
  return name;
}

// ---- Dashboards ----

// A message can go in parts: the first one says that it is text, the last one that it is complete.
enum class Part : uint8_t { whole = 0x81, first = 0x01, middle = 0x00, last = 0x80 };

void sendText(WiFiClient &client, std::string_view text, Part part = Part::whole) {
  std::string frame(1, char(part));
  if (text.size() < 126)
    frame += char(text.size());
  else
    (frame += char(126)) += {char(text.size() >> 8), char(text.size())};
  frame += text;
  // One that does not read, like a phone that sleeps, may not hold up the others. It connects again.
  client.setTimeout(500);
  if (client.write(frame.data(), frame.size()) != frame.size()) client.abort();
}

std::string stateMessage() {
  Json json;
  json.open('{');
  json.key("state");
  json.value(state);
  json.close('}');
  return json.str();
}

void broadcast(const std::string &text) {
  for (auto &client : dashboards)
    if (client.connected()) sendText(client, text);
}

// The list goes from the card to the dashboards file by file, so that it never has to fit into the RAM.
void sendFiles() {
  const card::Session session;
  state.connected = session.error().empty();
  state.firmware = session.error();
  if (!state.connected) return;
  const auto part = [](Part kind, const std::string &text) {
    for (auto &client : dashboards)
      if (client.connected()) sendText(client, text, kind);
  };
  part(Part::first, R"({"files":[)");
  bool any = false;
  card::list([&](const char *path, const char *name, uint32_t size) {
    marlink::File file;
    file.path = path;
    file.name = name;
    file.size = size;
    Json json;
    if (std::exchange(any, true)) json.raw(",");
    file.write(json);
    part(Part::middle, json.str());
  });
  part(Part::last, "]}");
}

void join(std::string_view text) {
  const size_t line = text.find('\n');
  if (line == text.npos) return;
  WiFi.persistent(true);
  WiFi.mode(WIFI_AP_STA);
  WiFi.begin(std::string(text.substr(0, line)).c_str(), std::string(text.substr(line + 1)).c_str());
  restartWanted = true;
}

void onMessage(std::string_view text) {
  if (text == "files") filesWanted = true;
  if (text.substr(0, 5) == "wifi ") join(text.substr(5));
  if (text.substr(0, 7) == "remove ") {
    const card::Session session;
    if (session.error().empty()) card::remove(cardName(std::string(text.substr(7))));
    filesWanted = true;
  }
}

void openDashboard(Request &request) {
  if (foreign(request)) return request.client.stop();
  WiFiClient *place = std::find_if(dashboards, dashboards + MAX_DASHBOARDS, [](WiFiClient &c) { return !c.connected(); });
  if (place == dashboards + MAX_DASHBOARDS) place = dashboards;
  uint8_t hash[20];
  sha1((request.header("Sec-WebSocket-Key") + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").c_str(), hash);
  const String answer = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " +
                        base64::encode(hash, sizeof hash, false) + "\r\n\r\n";
  request.client.print(answer);
  *place = request.client;
  sendText(*place, stateMessage());
  filesWanted = true;
}

// Messages of dashboards are short, so a whole one is there or arrives at once.
void readDashboard(WiFiClient &client) {
  if (client.available() < 6) return;
  uint8_t head[4], mask[4];
  client.read(head, 2);
  size_t size = head[1] & 0x7F;
  if (size == 126) {
    client.read(head + 2, 2);
    size = head[2] << 8 | head[3];
  }
  std::string text(std::min(size, MAX_MESSAGE), '\0');
  client.setTimeout(200);
  if (size > MAX_MESSAGE || client.readBytes(mask, 4) != 4 || client.readBytes(text.data(), size) != size || (head[0] & 15) == 8)
    return client.stop();
  for (size_t i = 0; i < size; i++) text[i] ^= mask[i % 4];
  if ((head[0] & 15) == 1) onMessage(text);
}

// ---- Requests ----

// size: the bytes to receive, or a few more.
template <class Read>
std::string save(const std::string &wanted, uint32_t size, Read read) {
  const std::string name = cardName(wanted);
  if (name.empty()) return "The file has no name";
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
  const auto packing = marlink::Packing::of({start, size_t(begun)});
  marlink::Unpacker unpacker;
  if (const auto error = unpacker.start(packing); !error.empty()) return error;

  const card::Session session;
  if (!session.error().empty()) return session.error();
  card::Writer writer;
  constexpr uint32_t USUAL_PACKING = 10;  // G-code gets 4 to 8 times smaller. More than this works too, but slower
  if (!writer.open(name, packing.compressor ? size * USUAL_PACKING : size)) return writer.error();
  state.job.status = marlink::State::Job::Status::uploading;
  state.job.file = name;
  state.job.total = size;
  state.job.done = 0;

  // Whole sectors at even addresses: anything else goes to the card byte by byte.
  size_t have = 0;
  const auto flush = [&] { return writer.write(reinterpret_cast<uint8_t *>(buffer), std::exchange(have, 0)); };
  const auto put = [&](const uint8_t *data, size_t count) {
    while (count) {
      const size_t part = std::min(count, sizeof buffer - have);
      memcpy(buffer + have, data, part);
      have += part, data += part, count -= part;
      if (have == sizeof buffer && !flush()) return false;
    }
    return true;
  };
  auto show = [shownAt = uint32_t(0)](size_t received) mutable {
    state.job.done += received;
    if (millis() - shownAt < 250) return;
    shownAt = millis();
    broadcast(stateMessage());
  };
  if (packing.compressor) {
    char packed[512];
    for (;;) {
      const int got = read(packed, sizeof packed);
      if (got < 0) return "The connection was lost";
      if (!got) break;
      if (!unpacker.add(reinterpret_cast<uint8_t *>(packed), got, put))
        return writer.error().empty() ? "The compressed file is damaged" : writer.error();
      show(got);
    }
    if (!unpacker.complete()) return "The compressed file is not complete";
  } else {
    window = WINDOW_PLAIN * TCP_MSS;
    put(reinterpret_cast<uint8_t *>(start), begun);
    for (;;) {
      const int got = fill(buffer + have, sizeof buffer - have);
      if (got < 0) return "The connection was lost";
      if (!got) break;
      have += got;
      if (!flush()) return writer.error();
      show(got);
    }
  }
  return flush() && writer.finish() ? "" : writer.error();
}

void upload(Request &request) {
  const uint32_t start = millis();
  bool print = request.value("print") == "1";
  const uint32_t atMost = request.left;  // before the form is read: that takes the first part of the file with it
  auto body = [&request](char *to, size_t size) { return request.read(to, size); };
  const std::string type = request.header("Content-Type");
  const size_t boundary = type.find("boundary=");
  std::string error;
  if (boundary == type.npos)
    error = save(request.value("name"), atMost, body);
  else {
    std::string mark = type.substr(boundary + 9);
    mark = mark.substr(0, mark.find(';'));
    if (mark.size() > 1 && mark.front() == '"') mark = mark.substr(1, mark.size() - 2);
    const auto form = std::make_unique<marlink::Multipart<decltype(body)>>(body, mark);
    error = form->findFile() ? save(form->filename, atMost, [&](char *to, size_t size) { return form->read(to, size); })
                             : "There is no file in the request";
    print = print || form->print;
  }
  state.job = {};
  filesWanted = true;
  if (error.empty() && print) error = "The file is on the SD card, but this board cannot start prints: start it at the printer";
  Json json;
  json.open('{');
  json.key("error");
  json.value(error);
  json.key("milliseconds");
  json.value(uint32_t(millis() - start));
  json.close('}');
  request.answer(error.empty() ? "201 Created" : "409 Conflict", "application/json", json.str());
  // Closing while the rest of the file is on its way would make the client miss the answer.
  for (const uint32_t since = millis(); millis() - since < PATIENCE_MS && request.read(buffer, sizeof buffer) > 0;) {}
}

// A new firmware as the request's body. With /update?other also one that is not Marlink.
void update(Request &request) {
  const auto refuse = [&](const char *reason) { request.answer("400 Bad Request", "text/plain", reason); };
  if (!Update.begin(request.left)) return refuse("Wrong size, or press RST once after an update over USB");
  bool mine = request.query == "other";
  std::string seen;
  while (request.left) {
    const int got = request.read(buffer, sizeof buffer);
    if (got <= 0 || Update.write(reinterpret_cast<uint8_t *>(buffer), got) != size_t(got)) break;
    seen.append(buffer, got);
    mine = mine || seen.find(MARK) != seen.npos;
    seen.erase(0, seen.size() - std::min(seen.size(), sizeof MARK));
  }
  if (request.left || !mine) {
    Update.end();  // not complete: this forgets it
    return refuse("The upload stopped, or is not a Marlink firmware for this board");
  }
  if (!Update.end()) return refuse("The firmware is damaged");
  request.answer("200 OK", "text/plain", "Restarting with the new firmware\n");
  restartWanted = true;
}

// GET /download?name=part.gcode
void download(Request &request) {
  const card::Session session;
  if (!session.error().empty()) return request.answer("409 Conflict", "text/plain", session.error());
  bool started = false;
  const bool found = card::read(cardName(request.value("name")), buffer, sizeof buffer, [&](const uint8_t *data, size_t size, uint32_t total) {
    if (!std::exchange(started, true))
      request.client.printf("HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: %u\r\nConnection: close\r\n\r\n", total);
    return request.client.write(data, size) == size;
  });
  if (!started) request.answer(found ? "200 OK" : "404 Not Found", "text/plain", found ? "" : "No such file");
}

void device(Request &request) {
  Json json;
  json.open('{');
  json.key("built");
  json.value(__DATE__ " " __TIME__);
  json.key("board");
  json.value(MARK);
  json.key("uptimeSeconds");
  json.value(uint32_t(millis() / 1000));
  json.key("resetReason");
  json.value(ESP.getResetReason().c_str());
  json.key("freeMemory");
  json.value(uint32_t(ESP.getFreeHeap()));
  json.key("signal");
  json.raw(std::to_string(WiFi.RSSI()));
  json.key("printerUsesCard");
  json.value(card::printerActive());
  json.close('}');
  request.answer("200 OK", "application/json", json.str());
}

void serve(WiFiClient client) {
  Request request{client};
  std::string &text = request.headers;
  client.setNoDelay(true);
  for (const uint32_t since = millis(); text.size() < 4 || text.compare(text.size() - 4, 4, "\r\n\r\n");) {
    if (client.available())
      text += char(client.read());
    else if (!client.connected() || millis() - since > 1000)
      return client.stop();
    else
      yield();
    if (text.size() > MAX_HEADERS) return client.stop();
  }
  const size_t space = text.find(' '), end = text.find(' ', space + 1);
  request.method = text.substr(0, space);
  request.path = text.substr(space + 1, end - space - 1);
  if (const size_t mark = request.path.find('?'); mark != std::string::npos) {
    request.query = request.path.substr(mark + 1);
    request.path.erase(mark);
  }
  if (request.path.compare(0, 2, "//") == 0) request.path.erase(0, 1);
  window = WINDOW * TCP_MSS;
  request.left = strtoul(request.header("Content-Length").c_str(), nullptr, 10);
  const std::string &path = request.path;
  const auto json = [&](const char *body) { request.answer("200 OK", "application/json", body); };

  if (path == "/ws") return openDashboard(request);
  if (request.method == "POST") {
    if (foreign(request))
      request.answer("400 Bad Request", "text/plain", "Not from this page");
    else {
      if (!request.header("Expect").empty()) client.print("HTTP/1.1 100 Continue\r\n\r\n");
      if (path == "/upload" || path == "/api/files/local")
        upload(request);
      else if (path == "/update")
        update(request);
      else
        request.answer("404 Not Found", "text/plain", "Not here");
    }
  } else if (path == "/")
    request.answer("200 OK", "text/html", {reinterpret_cast<const char *>(PAGE), sizeof PAGE},
                   "Content-Encoding: gzip\r\nCache-Control: no-cache\r\n");
  else if (path == "/device")
    device(request);
  else if (path == "/download")
    download(request);
  // What slicers ask an OctoPrint before they send it a file.
  else if (path == "/api/version")
    json(R"({"api":"0.1","server":"1.10.0","text":"OctoPrint API of Marlink"})");
  else if (path == "/api/server")
    json(R"({"version":"1.10.0","safemode":null})");
  else
    request.answer("404 Not Found", "text/plain", "Not here");
  widen(client, false);
  client.stop();
}

void startWifi() {
  WiFi.hostname(CARD_NAME);
  WiFi.setSleepMode(WIFI_NONE_SLEEP);
  WiFi.setAutoReconnect(true);
  WiFi.persistent(true);
  bool known = WiFi.SSID().length() > 0;
#ifdef WIFI_NAME
  if (WiFi.SSID() != WIFI_NAME) {
    WiFi.mode(WIFI_STA);
    WiFi.begin(WIFI_NAME, WIFI_PASSWORD);
    known = true;
  } else
#endif
      if (known) {
    WiFi.mode(WIFI_STA);
    WiFi.begin();
  }
  if (!known) {
    WiFi.persistent(false);
    WiFi.mode(WIFI_AP);
    WiFi.softAP(CARD_NAME);
  }
  state.setup = !known;
}

}  // namespace

void setup() {
  card::begin();
  pinMode(LED, OUTPUT);
  digitalWrite(LED, HIGH);
  state.version = marlink::VERSION;
  state.machine = "Marlink SD card";
  state.card = state.connected = true;  // the card is only looked at when somebody asks: the printer may need it now
  startWifi();
  MDNS.begin(CARD_NAME);
  MDNS.addService("http", "tcp", 80);
  server.begin();
  server.setNoDelay(true);
}

void loop() {
  static std::string shown;
  MDNS.update();
  if (WiFiClient client = server.accept()) {
    digitalWrite(LED, LOW);
    serve(client);
    digitalWrite(LED, HIGH);
  }
  for (auto &client : dashboards) readDashboard(client);
  if (std::exchange(filesWanted, false)) {
    sendFiles();
  }
  if (std::string now = stateMessage(); now != shown) {
    broadcast(now);
    shown = std::move(now);
  }
  if (restartWanted) {
    delay(500);
    ESP.restart();
  }
  delay(1);
}
