// What every ESP8266 version of Marlink has: the WiFi, the web server, the dashboards' connections, and updates.
#pragma once
#include <string>
#include <string_view>

#include "../core/json.hpp"
#include "http.hpp"

namespace device {

inline constexpr size_t MAX_DASHBOARDS = 4;
extern WiFiClient dashboards[MAX_DASHBOARDS];
// It restarts once the last answers are out.
extern bool restartWanted;

struct Version {
  const char *name;   // of the device in the network: name.local
  const char *board;  // of what: no other firmware has this text in it, and an update has to
  int led;            // lit while it serves a request. -1: there is none
  // Everything that is not the same for all. False: there is no such thing here.
  bool (*serve)(Request &request);
  void (*onDashboard)(WiFiClient &client);
  void (*onMessage)(std::string_view text);
  void (*describe)(marlink::Json &json);  // more for /device
};

// True when there is no WiFi network yet, and the device opens its own to ask for one.
bool start(const Version &version);
// Announces something over mDNS, with pairs of texts, up to a nullptr.
void announce(const char *service, std::initializer_list<const char *> texts = {});
// The same for ever, different for every device, like a UUID.
std::string id();
// Joins the network and saves it if that works, and restarts in any case: with a wrong password its own network is back.
void join(std::string_view name, std::string_view password);

// To call again and again.
void keepOnline();
void serveNext();
void readDashboards();
void restartIfWanted();

// A message can go in parts: the first one says that it is text, the last one that it is complete.
enum class Part : uint8_t { whole = 0x81, first = 0x01, middle = 0x00, last = 0x80 };
std::string frameHead(size_t size, Part part = Part::whole);
void addFrame(std::string &to, std::string_view text, Part part = Part::whole);
// One that does not read, like a phone that sleeps, may not hold up the others. It connects again.
void send(WiFiClient &client, std::string_view data);
// The RAM that an upload has to leave alone, with what the dashboards get in the meantime.
uint32_t spareRam();

// The answer to an upload, in the form of OctoPrint's.
void answerUpload(Request &request, const std::string &error, uint32_t milliseconds);
// Finds the file in the request, as slicers and browsers send it or as the plain body, and passes it on:
// save(name, size at most, print, read) returns what went wrong. print may change until read returns 0.
template <class Save>
void receive(Request &request, Save save);

}  // namespace device

#include "../core/multipart.hpp"
#include <memory>

template <class Save>
void device::receive(Request &request, Save save) {
  const uint32_t start = millis();
  request.patience = marlink::UPLOAD_PATIENCE_MS;
  const bool print = request.value("print") == "1";
  const uint32_t atMost = request.left;  // before the form is read: that takes the first part of the file with it
  auto body = [&request](char *to, size_t size) { return request.read(to, size); };
  const std::string type = request.header("Content-Type");
  const size_t boundary = type.find("boundary=");
  std::string error;
  if (boundary == type.npos)
    error = save(request.value("name"), atMost, print, body);
  else {
    std::string mark = type.substr(boundary + 9);
    mark = mark.substr(0, mark.find(';'));
    if (mark.size() > 1 && mark.front() == '"') mark = mark.substr(1, mark.size() - 2);
    const auto form = std::make_unique<marlink::Multipart<decltype(body)>>(body, mark);
    form->print = print;
    error = form->findFile() ? save(form->filename, atMost, form->print, [&](char *to, size_t size) { return form->read(to, size); })
                             : "There is no file in the request";
  }
  request.patience = PATIENCE_MS;
  answerUpload(request, error, millis() - start);
}
