// Marlink for ESP8266 modules on the serial port of the printer's board, such as the ESP-01S and the ESP-07: the same as the
// ESP32 version, with less RAM and without the fast upload over SPI.
#include "../../Configuration.h"
#include "../device.hpp"
#include "printer.hpp"

namespace {

constexpr uint32_t ENOUGH_RAM = 12000;
bool nested = false;  // a request is served while an upload waits

void work() {
  printer::run();
  device::readDashboards();
}

// An upload takes minutes, and everybody else goes on meanwhile: the dashboards, and whoever asks for the temperatures.
void whileWaiting() {
  // The stack has only 4 KB: the request in between waits for its data and does nothing else.
  if (nested) return yield();
  work();
  // With little RAM left, the next request waits until some of it is free again.
  if (printer::uploading() && ESP.getFreeHeap() > ENOUGH_RAM) {
    nested = true;
    const uint32_t mine[] = {window, spare};
    device::keepOnline();
    device::serveNext();
    window = mine[0], spare = mine[1];
    nested = false;
  }
  yield();
}

void upload(Request &request) {
  spare = device::spareRam();
  window = TCP_WND;  // the serial port is much slower than the network
  device::receive(request, [](const std::string &name, uint32_t atMost, const bool &print, auto read) {
    return printer::upload(name, atMost, print, read, whileWaiting);
  });
}

// OctoPrint's API, except for the upload of files.
void octoprint(Request &request) {
  if (request.left > 1024) return request.answer("400 Bad Request", "text/plain", "Too long");
  std::string body(request.left, '\0');
  for (size_t have = 0; have < body.size();) {
    const int got = request.read(body.data() + have, body.size() - have);
    if (got <= 0) return;
    have += got;
  }
  const auto response = printer::octoprint(request.method, request.path, body);
  const std::string more = response.location.empty() ? "" : "Location: " + response.location + "\r\n";
  // Everybody goes by the number. The words are for people.
  request.answer((std::to_string(response.status) + (response.status < 300 ? " OK" : " Refused")).c_str(), "application/json",
                 response.json, more.c_str());
}

bool serve(Request &request) {
  const std::string &path = request.path;
  if (request.method == "POST" && printer::uploading() && (path == "/upload" || path == "/api/files/local" || path == "/update"))
    request.answer("400 Bad Request", "text/plain", "Another upload is running");
  else if (request.method == "POST" && (path == "/upload" || path == "/api/files/local"))
    upload(request);
  else if (path.compare(0, 5, "/api/") == 0 || path.compare(0, 8, "/plugin/") == 0)
    octoprint(request);
  else
    return false;
  return true;
}

}  // namespace

void setup() {
  const bool setup = device::start({DEVICE_NAME, "Marlink for ESP8266 modules", -1, serve,
                                    [](WiFiClient &) { printer::clientConnected(); },
                                    [](std::string_view text) { printer::clientMessage(text); }, [](marlink::Json &) {}});
  // Home Assistant finds OctoPrint this way, and offers to add it.
  device::announce("octoprint", {"path", "/", "uuid", device::id().c_str(), "api", "0.1", "version", "1.10.0"});
  printer::start(setup);
  meanwhile = whileWaiting;
}

void loop() {
  device::keepOnline();
  work();
  device::serveNext();
  device::restartIfWanted();
  delay(1);
}
