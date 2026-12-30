#include "device.hpp"

#include <ESP8266WiFi.h>
#include <ESP8266mDNS.h>
#include <Hash.h>
#include <WiFiUdp.h>
#include <Updater.h>
#include <base64.h>
#include <sntp.h>

#include <algorithm>

#include "../Configuration.h"
#include "../core/generated/page.hpp"
#include "../core/portal.hpp"
#include "code_memory.hpp"
#include "no_ipv6.hpp"

// digitalWrite and pinMode stop the PWM of a pin. There is none here, and without these the core brings all of it along.
extern "C" int stopWaveform(uint8_t) { return false; }
extern "C" bool _stopPWM(uint8_t) { return false; }

// The one of the WiFi library, which the network library hides behind a macro.
#undef netif_set_down
extern "C" netif *eagle_lwip_getif(int index);
extern "C" void netif_set_down(netif *);

namespace device {

using marlink::Json;

WiFiClient dashboards[MAX_DASHBOARDS];
bool restartWanted = false;

namespace {

constexpr size_t MAX_HEADERS = 2048, MAX_MESSAGE = 512;
Version version;
WiFiServer server(80);
bool setup = false;                   // there is no network to join, so it asks for one over a network of its own
bool lost = false;                    // because the saved one was not there for a long time: maybe there is a new router
std::string inReach;                  // then, the networks to choose from, as JSON for the page
WiFiUDP names;                        // then, every name leads here, so phones open the page by themselves
uint32_t losses = 0, lossReason = 0;  // of the WiFi connection, and why the last time
char (&buffer)[sizeof codeMemory.buffer] = codeMemory.buffer;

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

// Nothing may be sent to a router that is gone: the WiFi library has already freed what it needs for that, and crashes.
void networkDown() {
  if (netif *station = eagle_lwip_getif(STATION_IF)) netif_set_down(station);
}

// In memory that survives a restart, but not a power cut: then it is some other number. The first 32 words are for updates.
constexpr uint32_t SETUP_WANTED = 0x5E709A3D, NEXT_START = 64;
[[noreturn]] void restartIntoSetup() {
  uint32_t wanted = SETUP_WANTED;
  ESP.rtcUserMemoryWrite(NEXT_START, &wanted, sizeof wanted);
  ESP.restart();
  for (;;) delay(1);
}
bool setupWanted() {
  uint32_t wanted = 0, none = 0;
  ESP.rtcUserMemoryRead(NEXT_START, &wanted, sizeof wanted);
  ESP.rtcUserMemoryWrite(NEXT_START, &none, sizeof none);
  return wanted == SETUP_WANTED;
}

// Each try looks on all channels, and meanwhile the phones on this one hear nothing. So seldom while there are any.
void lookForSaved() {
  constexpr uint32_t RETRY_MS = 30000, RETRY_WITH_PHONES_MS = 300000;
  static uint32_t triedAt = 0;
  if (WiFi.status() == WL_CONNECTED) ESP.restart();  // it is back
  if (millis() - triedAt < (WiFi.softAPgetStationNum() ? RETRY_WITH_PHONES_MS : RETRY_MS)) return;
  triedAt = millis();
  WiFi.reconnect();
}

// The library connects again by itself, but not always. A board inside a printer has nobody to unplug it.
void stayOnline() {
  constexpr uint32_t RETRY_MS = 20000, RESTART_MS = 120000, SETUP_AFTER_MS = 300000;
  static uint32_t onlineAt = 0, triedAt = 0;
  static bool found = false;  // since the start
  const uint32_t now = millis();
  if (setup) {
    if (lost) lookForSaved();
    return;
  }
  if (WiFi.status() == WL_CONNECTED) {
    onlineAt = triedAt = now;
    found = true;
    return;
  }
  if (!found && now > SETUP_AFTER_MS) restartIntoSetup();
  if (found && now - onlineAt > RESTART_MS) ESP.restart();
  if (now - triedAt < RETRY_MS) return;
  triedAt = now;
  networkDown();
  WiFi.reconnect();  // not disconnect(): that also deletes the password from the flash
}

void startWifi() {
  sntp_servermode_dhcp(0);  // no clock is needed here, and asking the router for one can leak RAM
  WiFi.hostname(version.name);
  WiFi.setSleepMode(WIFI_NONE_SLEEP);
  WiFi.setAutoReconnect(true);
  WiFi.persistent(true);
  bool known = WiFi.SSID().length() > 0;
  lost = setupWanted() && known;
#ifdef WIFI_NAME
  if (WiFi.SSID() != WIFI_NAME) {
    WiFi.mode(WIFI_STA);
    WiFi.begin(WIFI_NAME, WIFI_PASSWORD);
    known = true;
  } else
#endif
      if (known && !lost) {
    WiFi.mode(WIFI_STA);
    WiFi.begin();
  }
  if (!known || lost) {
    if (lost) WiFi.setAutoReconnect(false);  // lookForSaved() does it, less often
    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    marlink::Networks networks;
    for (int i = WiFi.scanNetworks() - 1; i >= 0; i--) networks.add(WiFi.SSID(i).c_str(), WiFi.RSSI(i), WiFi.encryptionType(i) != ENC_TYPE_NONE);
    WiFi.scanDelete();
    inReach = networks.json(version.name);
    WiFi.mode(lost ? WIFI_AP_STA : WIFI_AP);
    WiFi.softAP(version.name);
    names.begin(53);
  }
  setup = !known || lost;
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
  // Everybody near can join its own network, so there it only takes the WiFi settings.
  if ((head[0] & 15) == 1 && (!setup || text.compare(0, 5, "wifi ") == 0)) version.onMessage(text);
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
  version.onDashboard(*place);
}

// A new firmware as the request's body. With /update?other also one that is not Marlink.
void update(Request &request) {
  const auto refuse = [&](const char *reason) { request.answer("400 Bad Request", "text/plain", reason); };
  if (!Update.begin(request.left)) return refuse("Wrong size, or press RST once after an update over USB");
  bool mine = request.query == "other";
  // The text can start in one piece and end in the next.
  const std::string_view mark = version.board;
  std::string end;
  window = TCP_WND;  // the flash is slow, so data only waits in the RAM
  while (request.left) {
    const int got = request.read(buffer, sizeof buffer);
    if (got <= 0 || Update.write(reinterpret_cast<uint8_t *>(buffer), got) != size_t(got)) break;
    if (mine) continue;
    const std::string_view piece(buffer, got);
    mine = piece.find(mark) != piece.npos || (end + std::string(piece.substr(0, mark.size()))).find(mark) != end.npos;
    end += piece.substr(piece.size() - std::min(piece.size(), mark.size()));
    end.erase(0, end.size() - std::min(end.size(), mark.size()));
  }
  if (request.left || !mine) {
    Update.end();  // not complete: this forgets it
    return refuse("The upload stopped, or is not a Marlink firmware for this board");
  }
  if (!Update.end()) return refuse("The firmware is damaged");
  request.answer("200 OK", "text/plain", "Restarting with the new firmware\n");
  restartWanted = true;
}

void describe(Request &request) {
  Json json;
  json.open('{');
  json.key("built");
  json.value(__DATE__ " " __TIME__);
  json.key("board");
  json.value(version.board);
  json.key("uptimeSeconds");
  json.value(uint32_t(millis() / 1000));
  json.key("resetReason");
  json.value(ESP.getResetReason().c_str());
  json.key("freeMemory");
  json.value(uint32_t(ESP.getFreeHeap()));
  json.key("largestFreeBlock");
  json.value(uint32_t(ESP.getMaxFreeBlockSize()));
  json.key("fragmentation");  // in percent
  json.value(uint32_t(ESP.getHeapFragmentation()));
  json.key("unusedStack");  // of 4096 bytes. At 0 the chip crashes
  json.value(uint32_t(ESP.getFreeContStack()));
  json.key("signal");
  json.raw(std::to_string(WiFi.RSSI()));
  json.key("connectionLosses");
  json.value(losses);
  json.key("lastLossReason");
  json.value(lossReason);
  version.describe(json);
  json.close('}');
  request.answer("200 OK", "application/json", json.str());
}

// Connections that wait for their next request. A network drive sends some 28 requests for every small file, and opening a
// connection takes longer than most answers.
constexpr uint32_t KEEP_MS = 15000;
struct Kept {
  WiFiClient client;
  uint32_t since = 0;
} keptClients[4];

void close(WiFiClient &client) {
  widen(client, false);
  client.stop();
}

void keep(const WiFiClient &client) {
  Kept *place = keptClients;
  for (Kept &other : keptClients) {
    if (!other.client) {
      place = &other;
      break;
    }
    if (millis() - other.since > millis() - place->since) place = &other;  // the one that waits the longest
  }
  if (place->client) close(place->client);
  *place = {client, millis()};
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
  request.reusable = text.compare(end, 10, " HTTP/1.1\r") == 0 && strcasecmp(request.header("Connection").c_str(), "close");
  if (!request.header("Expect").empty()) client.print("HTTP/1.1 100 Continue\r\n\r\n");
  const std::string &path = request.path;

  if (path == "/ws") return openDashboard(request);
  if (request.method == "POST" && foreign(request))
    request.answer("400 Bad Request", "text/plain", "Not from this page");
  else if (!setup && version.serve(request)) {  // in setup only the WiFi form: the DNS writes into the buffer of an upload
  } else if (request.method == "POST" && path == "/update" && !lost)
    update(request);
  else if (request.method == "GET" && path == "/")
    request.answer("200 OK", "text/html", {reinterpret_cast<const char *>(PAGE), sizeof PAGE},
                   "Content-Encoding: gzip\r\nCache-Control: no-cache\r\n");
  else if (request.method == "GET" && path == "/device")
    describe(request);
  else if (setup && path == "/networks")
    request.answer("200 OK", "application/json", inReach);
  else if (setup)  // phones ask for some page of their own to see whether there is internet: this leads them to mine
    request.answer("302 Found", "text/plain", "", "Location: http://192.168.4.1/\r\n");
  else
    request.answer("404 Not Found", "text/plain", "Not here");
  if (request.kept && client.connected()) return keep(client);
  close(client);
}

}  // namespace

bool start(const Version &which) {
  version = which;
  if (version.led >= 0) {
    pinMode(version.led, OUTPUT);
    digitalWrite(version.led, HIGH);
  }
  static const auto onLoss = WiFi.onStationModeDisconnected([](const WiFiEventStationModeDisconnected &event) {
    networkDown();
    losses++;
    lossReason = event.reason;
  });
  startWifi();
  mdns.begin(version.name);
  announce("http");
  server.begin();
  server.setNoDelay(true);
  return setup;
}

void announce(const char *service, std::initializer_list<const char *> texts) {
  mdns.addService(service, "tcp", 80);
  for (auto text = texts.begin(); text != texts.end(); text += 2) mdns.addServiceTxt(service, "tcp", text[0], text[1]);
}

std::string id() {
  uint8_t mac[6];
  WiFi.macAddress(mac);
  char text[37];
  snprintf(text, sizeof text, "6d61726c-696e-4b00-8000-%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  return text;
}

void join(std::string_view name, std::string_view password) {
  const std::string ssid(name), secret(password);
  WiFi.mode(WIFI_AP_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(ssid.c_str(), secret.c_str());
  for (const uint32_t since = millis(); WiFi.status() != WL_CONNECTED && millis() - since < 15000;) delay(50);
  if (WiFi.status() == WL_CONNECTED) {
    WiFi.persistent(true);
    WiFi.begin(ssid.c_str(), secret.c_str());
  } else if (lost)
    restartIntoSetup();  // to ask again at once
  restartWanted = true;
}

void keepOnline() {
  stayOnline();
  if (!setup && WiFi.status() != WL_CONNECTED) return;
  mdns.run();
  noIpv6::update(version.name);
  if (!setup || !names.parsePacket()) return;
  auto *packet = reinterpret_cast<uint8_t *>(buffer);
  const size_t size = marlink::answerDns(packet, std::max(names.read(packet, 512), 0), 512, {192, 168, 4, 1});
  if (!size) return;
  names.beginPacket(names.remoteIP(), names.remotePort());
  names.write(packet, size);
  names.endPacket();
}

void serveNext() {
  WiFiClient client = server.accept();
  if (client && !client.available()) return keep(client);  // browsers open some in advance
  for (Kept &place : keptClients) {
    if (client) break;
    if (!place.client) continue;
    if (place.client.available())
      client = std::exchange(place.client, WiFiClient());
    else if (!place.client.connected() || millis() - place.since > KEEP_MS) {
      close(place.client);
      place.client = WiFiClient();
    }
  }
  if (!client) return;
  if (version.led >= 0) digitalWrite(version.led, LOW);
  serve(client);
  if (version.led >= 0) digitalWrite(version.led, HIGH);
}

void readDashboards() {
  for (auto &client : dashboards) readDashboard(client);
}

void restartIfWanted() {
  if (!restartWanted) return;
  delay(500);
  ESP.restart();
}

std::string frameHead(size_t size, Part part) {
  if (size < 126) return {char(part), char(size)};
  return {char(part), char(126), char(size >> 8), char(size)};
}

void addFrame(std::string &to, std::string_view text, Part part) {
  to += frameHead(text.size(), part);
  to += text;
}

void send(WiFiClient &client, std::string_view data) {
  client.setTimeout(500);
  if (client.write(data.data(), data.size()) != data.size()) client.abort();
}

uint32_t spareRam() {
  return SPARE_RAM + PACKET_RAM * std::count_if(dashboards, dashboards + MAX_DASHBOARDS, [](WiFiClient &c) { return c.connected(); });
}

void answerUpload(Request &request, const std::string &error, uint32_t milliseconds) {
  Json json;
  json.open('{');
  json.key("error");
  json.value(error);
  json.key("milliseconds");
  json.value(milliseconds);
  json.close('}');
  request.answer(error.empty() ? "201 Created" : "409 Conflict", "application/json", json.str());
  request.drain(buffer, sizeof buffer);
}

}  // namespace device
