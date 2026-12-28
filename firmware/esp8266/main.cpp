// Marlink for WiFi SD cards with an ESP8266, such as the BTT TF Cloud: they go into the printer's SD slot, and have no
// connection to Marlin. So this takes files, and nothing else: from the dashboard, slicers, and as a network drive.
#include <ESP8266WiFi.h>
#include <ESP8266mDNS.h>
#include <Hash.h>
#include <Updater.h>
#include <base64.h>
#include <sntp.h>

#include <algorithm>
#include <memory>
#include <new>

#include "../Configuration.h"
#include "../core/generated/page.hpp"
#include "../core/generated/protocol.hpp"
#include "../core/multipart.hpp"
#include "../core/upload.hpp"
#include "card.hpp"
#include "dav.hpp"
#include "http.hpp"
#include "no_ipv6.hpp"

// Another name than that of the ESP32 version: a printer can have both.
#define CARD_NAME DEVICE_NAME "-sd"

// digitalWrite and pinMode stop the PWM of a pin. There is none here, and without these the core brings all of it along.
extern "C" int stopWaveform(uint8_t) { return false; }
extern "C" bool _stopPWM(uint8_t) { return false; }

// The one of the WiFi library, which the network library hides behind a macro.
#undef netif_set_down
extern "C" netif *eagle_lwip_getif(int index);
extern "C" void netif_set_down(netif *);

namespace {

using marlink::Json;
constexpr size_t MAX_HEADERS = 2048, MAX_MESSAGE = 512, MAX_DASHBOARDS = 4;
constexpr int LED = 2;
// Another firmware does not have this in it.
constexpr char MARK[] = "Marlink for ESP8266 SD cards";

WiFiServer server(80);
WiFiClient dashboards[MAX_DASHBOARDS];
marlink::State state;
bool restartWanted = false, filesWanted = false;
uint32_t losses = 0, lossReason = 0;  // of the WiFi connection, and why the last time
// The one buffer for whatever moves data: only one request is served at a time. It takes what is left of the memory for
// code, which is of no use for anything else: flash_constants.py keeps it free. Single bytes are slow there, words are not.
char (&buffer)[4096] = *reinterpret_cast<char (*)[4096]>(0x40107000);

// The library sends in update(), and may let the network work meanwhile. A packet that arrives then would start the library
// again in the middle of that, and both would free the same memory. So packets wait until it is done. As in ESPHome.
class Mdns : public esp8266::MDNSImplementation::MDNSResponder {
 public:
  void run() {
    if (!m_pUDPContext) {
      update();
      return;
    }
    m_pUDPContext->onRx([this] {
      if (!running) _callProcess();
    });
    running = true;
    update();
    while (m_pUDPContext && m_pUDPContext->next()) _parseMessage();
    running = false;
  }

 private:
  volatile bool running = false;
} mdns;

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

void join(std::string_view text) {
  const size_t line = text.find('\n');
  if (line == text.npos) return;
  WiFi.persistent(true);
  WiFi.mode(WIFI_AP_STA);
  WiFi.begin(std::string(text.substr(0, line)).c_str(), std::string(text.substr(line + 1)).c_str());
  restartWanted = true;
}

void onMessage(std::string_view text) {
  if (text == "files") {
    card::forget();  // somebody wants to see what is really there
    filesWanted = true;
  }
  if (text.substr(0, 5) == "wifi ") join(text.substr(5));
  if (text.substr(0, 7) == "remove ") {
    const std::string name = cardName(std::string(text.substr(7)));
    if (!name.empty()) card::remove(name);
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

// size: the bytes to receive, or a few more. 0: not known, then writing is slower.
template <class Read>
std::string save(const std::string &path, uint32_t size, Read read) {
  const std::string name = path.substr(path.find_last_of('/') + 1);
  if (name.empty()) return "The file has no name";
  struct Shown {
    ~Shown() {
      state.job = {};
      filesWanted = true;
    }
  } const shown;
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
  spare = SPARE_RAM;
  for (auto &client : dashboards) spare += client.connected() ? PACKET_RAM : 0;  // each gets messages in the meantime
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
  const uint32_t start = millis();
  bool print = request.value("print") == "1";
  const uint32_t atMost = request.left;  // before the form is read: that takes the first part of the file with it
  auto body = [&request](char *to, size_t size) { return request.read(to, size); };
  const std::string type = request.header("Content-Type");
  const size_t boundary = type.find("boundary=");
  std::string error;
  if (boundary == type.npos)
    error = save(cardName(request.value("name")), atMost, body);
  else {
    std::string mark = type.substr(boundary + 9);
    mark = mark.substr(0, mark.find(';'));
    if (mark.size() > 1 && mark.front() == '"') mark = mark.substr(1, mark.size() - 2);
    const auto form = std::make_unique<marlink::Multipart<decltype(body)>>(body, mark);
    error = form->findFile() ? save(cardName(form->filename), atMost, [&](char *to, size_t size) { return form->read(to, size); })
                             : "There is no file in the request";
    print = print || form->print;
  }
  if (error.empty() && print) error = "The file is on the SD card, but this board cannot start prints: start it at the printer";
  Json json;
  json.open('{');
  json.key("error");
  json.value(error);
  json.key("milliseconds");
  json.value(uint32_t(millis() - start));
  json.close('}');
  request.answer(error.empty() ? "201 Created" : "409 Conflict", "application/json", json.str());
  request.drain(buffer, sizeof buffer);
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

void sendFile(Request &request, const std::string &path) {
  bool started = false;
  // Sending from the memory for code takes 40% longer, and here there is RAM to spare: no upload can run now.
  const std::unique_ptr<char[]> fast(new (std::nothrow) char[sizeof buffer]);
  const std::string error = card::read(path, fast ? fast.get() : buffer, sizeof buffer, [&](const uint8_t *data, size_t size, uint32_t total) {
    if (!std::exchange(started, true)) {
      sendAhead(request.client);
      request.client.printf("HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: %u\r\nConnection: close\r\n\r\n", total);
    }
    return request.client.write(data, size) == size;
  });
  if (!started) request.answer(error.empty() ? "200 OK" : "404 Not Found", "text/plain", error);
  if (started) sentAll(request.client);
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
  json.key("connectionLosses");
  json.value(losses);
  json.key("lastLossReason");
  json.value(lossReason);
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
  request.chunked = strcasecmp(request.header("Transfer-Encoding").c_str(), "chunked") == 0;
  if (!request.header("Expect").empty()) client.print("HTTP/1.1 100 Continue\r\n\r\n");
  const std::string &path = request.path;
  const auto json = [&](const char *body) { request.answer("200 OK", "application/json", body); };

  if (path == "/ws") return openDashboard(request);
  if (dav::handles(request)) {
    const auto put = [&](const std::string &file, uint32_t size) {
      return save(file, size, [&request](char *to, size_t count) { return request.read(to, count); });
    };
    if (dav::serve(request, put, [&](const std::string &file) { sendFile(request, file); })) filesWanted = true;
    request.drain(buffer, sizeof buffer);
  } else if (request.method == "POST") {
    if (foreign(request))
      request.answer("400 Bad Request", "text/plain", "Not from this page");
    else {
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
    sendFile(request, cardName(request.value("name")));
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
  sntp_servermode_dhcp(0);  // no clock is needed here, and asking the router for one can leak RAM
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

// The library connects again by itself, but not always. A board inside a printer has nobody to unplug it.
// Nothing may be sent to a router that is gone: the WiFi library has already freed what it needs for that, and crashes.
void networkDown() {
  if (netif *station = eagle_lwip_getif(STATION_IF)) netif_set_down(station);
}

void stayOnline() {
  constexpr uint32_t RETRY_MS = 20000, RESTART_MS = 120000;
  static uint32_t onlineAt = 0, triedAt = 0;
  const uint32_t now = millis();
  if (state.setup || WiFi.status() == WL_CONNECTED) {
    onlineAt = triedAt = now;
    return;
  }
  if (now - onlineAt > RESTART_MS) ESP.restart();
  if (now - triedAt < RETRY_MS) return;
  triedAt = now;
  networkDown();
  WiFi.reconnect();  // not disconnect(): that also deletes the password from the flash
}

}  // namespace

void setup() {
  card::begin();
  pinMode(LED, OUTPUT);
  digitalWrite(LED, HIGH);
  state.version = marlink::VERSION;
  state.machine = "Marlink SD card";
  state.card = state.connected = true;  // the card is only looked at when somebody asks: the printer may need it now
  static const auto onLoss = WiFi.onStationModeDisconnected([](const WiFiEventStationModeDisconnected &event) {
    networkDown();
    losses++;
    lossReason = event.reason;
  });
  startWifi();
  mdns.begin(CARD_NAME);
  mdns.addService("http", "tcp", 80);
  mdns.addService("webdav", "tcp", 80);
  mdns.addServiceTxt("webdav", "tcp", "path", dav::ROOT);
  server.begin();
  server.setNoDelay(true);
}

void loop() {
  stayOnline();
  if (state.setup || WiFi.status() == WL_CONNECTED) {
    mdns.run();
    noIpv6::update(CARD_NAME);
  }
  if (WiFiClient client = server.accept()) {
    digitalWrite(LED, LOW);
    serve(client);
    digitalWrite(LED, HIGH);
  }
  for (auto &client : dashboards) readDashboard(client);
  if (std::exchange(filesWanted, false)) {
    sendFiles();
  }
  publish();
  if (restartWanted) {
    delay(500);
    ESP.restart();
  }
  delay(1);
}
