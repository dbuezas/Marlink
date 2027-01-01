#include "web.hpp"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <utility>
#include <string_view>

#include "../core/generated/page.hpp"
#include "../core/json.hpp"
#include "../core/multipart.hpp"
#include "../core/outbox.hpp"
#include "acks.hpp"
#include "blackbox.hpp"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "guard.hpp"
#include "lwip/sockets.h"
#include "pins.hpp"
#include "printer.hpp"
#include "wifi.hpp"

namespace web {

static httpd_handle_t server;
constexpr size_t MAX_MESSAGE = 4096;
constexpr size_t MAX_CLIENTS = 7;

static std::string header(httpd_req_t *request, const char *name) {
  std::string value(httpd_req_get_hdr_value_len(request, name), '\0');
  if (!value.empty()) httpd_req_get_hdr_value_str(request, name, value.data(), value.size() + 1);
  return value;
}

// Browsers let any web site send requests to any address, and say which site it was. Only my own page may control
// the printer. Programs like curl send no origin.
static bool foreign(httpd_req_t *request) {
  const std::string origin = header(request, "Origin");
  return !origin.empty() && origin != "http://" + header(request, "Host");
}

static esp_err_t page(httpd_req_t *request) {
  httpd_resp_set_type(request, "text/html");
  httpd_resp_set_hdr(request, "Content-Encoding", "gzip");
  httpd_resp_set_hdr(request, "Cache-Control", "no-cache");
  guard::served();
  return httpd_resp_send(request, reinterpret_cast<const char *>(PAGE), sizeof PAGE);
}

static esp_err_t beforeSocket(httpd_req_t *request) { return foreign(request) ? ESP_FAIL : ESP_OK; }

static esp_err_t afterSocket(httpd_req_t *request) {
  // One task serves everybody, so a dashboard that does not read may hold it up only for a moment. It connects again.
  const timeval patience{.tv_sec = 0, .tv_usec = 500000};
  setsockopt(httpd_req_to_sockfd(request), SOL_SOCKET, SO_SNDTIMEO, &patience, sizeof patience);
  guard::served();
  printer::clientConnected();
  return ESP_OK;
}

static esp_err_t socket(httpd_req_t *request) {
  httpd_ws_frame_t frame = {};
  if (const auto error = httpd_ws_recv_frame(request, &frame, 0); error != ESP_OK) return error;
  if (frame.len > MAX_MESSAGE) return ESP_FAIL;
  std::string text(frame.len, '\0');
  frame.payload = reinterpret_cast<uint8_t *>(text.data());
  if (frame.len)
    if (const auto error = httpd_ws_recv_frame(request, &frame, frame.len); error != ESP_OK) return error;
  if (frame.type == HTTPD_WS_TYPE_TEXT) printer::clientMessage(std::move(text));
  return ESP_OK;
}

static esp_err_t networks(httpd_req_t *request) {
  httpd_resp_set_type(request, "application/json");
  return httpd_resp_send(request, wifi::networks().data(), wifi::networks().size());
}

// Phones ask for some page of their own to see whether there is internet. During the first setup this leads them to mine.
static esp_err_t notFound(httpd_req_t *request, httpd_err_code_t error) {
  if (wifi::networks().empty()) return httpd_resp_send_err(request, error, "Not here");
  httpd_resp_set_status(request, "302 Found");
  httpd_resp_set_hdr(request, "Location", "http://192.168.4.1/");
  return httpd_resp_send(request, nullptr, 0);
}

static std::atomic<uint32_t> uploadStackLeft{0};  // of the last upload. 0: none yet

// The bytes of its stack that each task never used. At 0 the chip crashes.
static void describeStacks(marlink::Json &json) {
  json.open('{');
  // Mine that always run, then those of ESP-IDF: the web server, its timers and events, TCP/IP, WiFi and mDNS.
  for (const auto name : {"core", "guard", "httpd", "esp_timer", "sys_evt", "tiT", "wifi", "mdns"})
    if (const auto task = xTaskGetHandle(name)) {
      json.key(name);
      json.value(uint32_t(uxTaskGetStackHighWaterMark(task)));
    }
  if (uploadStackLeft) {
    json.key("upload");
    json.value(uploadStackLeft.load());
  }
  json.close('}');
}

// How the device itself is doing.
static esp_err_t device(httpd_req_t *request) {
  marlink::Json json;
  json.open('{');
  json.key("built");
  json.value(std::string_view(std::string(esp_app_get_description()->date) + " " + esp_app_get_description()->time));
  json.key("board");
  json.value(board::NAME);
  json.key("slot");
  json.value(esp_ota_get_running_partition()->label);
  json.key("onTrial");
  json.value(guard::onTrial());
  json.key("uptimeSeconds");
  json.value(uint32_t(esp_timer_get_time() / 1000000));
  json.key("resetReason");
  json.value(uint32_t(esp_reset_reason()));
  json.key("freeMemory");
  json.value(uint32_t(esp_get_free_heap_size()));
  json.key("leastFreeMemory");
  json.value(uint32_t(esp_get_minimum_free_heap_size()));
  json.key("largestFreeBlock");  // much less than what is free: it is in pieces
  json.value(uint32_t(heap_caps_get_largest_free_block(MALLOC_CAP_DEFAULT)));
  json.key("unusedStack");
  describeStacks(json);
  json.close('}');
  httpd_resp_set_type(request, "application/json");
  guard::served();
  return httpd_resp_send(request, json.str().data(), json.str().size());
}

static esp_err_t before(httpd_req_t *request) {
  const std::string text = blackbox::before();
  httpd_resp_set_type(request, "text/plain; charset=utf-8");
  return httpd_resp_send(request, text.data(), text.size());
}

static esp_err_t refuse(httpd_req_t *request, const char *reason) {
  httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, reason);
  return ESP_FAIL;  // closes the connection: the rest of the upload is of no use
}

// Closes the connections first. A program whose question gets neither an answer nor an end waits for minutes: 5 in
// the case of Home Assistant.
static void restart(void *) {
  vTaskDelay(pdMS_TO_TICKS(300));
  httpd_stop(std::exchange(server, nullptr));  // broadcast() must not use it any more
  vTaskDelay(pdMS_TO_TICKS(300));
  esp_restart();
}

// One upload to the printer at a time, in a task of its own, so that the dashboard goes on meanwhile.
static std::atomic<bool> uploading{false};

// A new firmware as the request's body: curl --data-binary @firmware.bin http://marlink.local/update
// With /update?other it also takes firmware that is not Marlink, for example to go back to ESP3D.
static esp_err_t update(httpd_req_t *request) {
  if (foreign(request)) return refuse(request, "Not from this page");
  if (uploading) return refuse(request, "An upload is running");  // the restart would take the web server away from it
  // While this firmware is on trial, the other slot holds the only one known to work.
  if (guard::onTrial()) return refuse(request, "The last update is not confirmed yet, try again in some seconds");
  const esp_partition_t *slot = esp_ota_get_next_update_partition(nullptr);
  if (!slot || !request->content_len || request->content_len > slot->size) return refuse(request, "Wrong size");
  esp_ota_handle_t handle;
  if (esp_ota_begin(slot, OTA_WITH_SEQUENTIAL_WRITES, &handle) != ESP_OK) return refuse(request, "Cannot write");
  // An update must also work when there is hardly any memory left: it may be what repairs that.
  static char little[256];
  constexpr size_t MUCH = 4096;
  const std::unique_ptr<char[]> much(new (std::nothrow) char[MUCH]);
  char *const data = much ? much.get() : little;
  const size_t most = much ? MUCH : sizeof little;
  for (size_t left = request->content_len; left;) {
    const int size = httpd_req_recv(request, data, std::min(left, most));
    if (size <= 0 || esp_ota_write(handle, data, size) != ESP_OK) {
      esp_ota_abort(handle);
      return refuse(request, "The upload stopped or is not a firmware");
    }
    left -= size;
  }
  const esp_app_desc_t &mine = *esp_app_get_description();
  esp_app_desc_t theirs;
  if (esp_ota_end(handle) != ESP_OK || esp_ota_get_partition_description(slot, &theirs) != ESP_OK ||
      (strcmp(mine.project_name, theirs.project_name) && !strstr(request->uri, "?other")))
    return refuse(request, "Not a Marlink firmware, or damaged");
  if (esp_ota_set_boot_partition(slot) != ESP_OK) return refuse(request, "Cannot start it");
  uploading = true;  // none may start any more
  httpd_resp_sendstr(request, "Restarting with the new firmware\n");
  // Another task, because the server's own cannot stop it.
  if (xTaskCreate(restart, "restart", 4096, nullptr, 5, nullptr) != pdPASS) esp_restart();
  return ESP_OK;
}

// ---- Uploads to the printer ----

static std::string queryValue(httpd_req_t *request, const char *key) {
  std::string query(httpd_req_get_url_query_len(request) + 1, '\0');
  if (httpd_req_get_url_query_str(request, query.data(), query.size()) != ESP_OK) return "";
  std::string value(query.size(), '\0');
  if (httpd_query_key_value(query.c_str(), key, value.data(), value.size()) != ESP_OK) return "";
  std::string decoded;
  for (const char *c = value.c_str(); *c; c++)
    if (*c == '%' && isxdigit(uint8_t(c[1])) && isxdigit(uint8_t(c[2]))) {
      const char hex[] = {c[1], c[2], 0};
      decoded += char(strtol(hex, nullptr, 16));
      c += 2;
    } else
      decoded += *c == '+' ? ' ' : *c;
  return decoded;
}

// Passes a file on to the printer. read: like httpd_req_recv(), 0 at the end of the file. print: may change until then.
template <class Read>
static std::string pass(const std::string &name, size_t size, const bool &print, Read read) {
  // The first bytes say whether the file is packed, which Marlin has to know before it gets any data.
  char start[marlink::Packing::HEADER];
  size_t have = 0;
  while (have < sizeof start) {
    const int got = read(start + have, sizeof start - have);
    if (got < 0) return "The connection was lost";
    if (!got) break;
    have += got;
  }
  const auto packing = marlink::Packing::of({start, have});
  const size_t blockSize = printer::startUpload(name, size, packing);
  size_t extra = have - packing.skip();  // read, but part of the file
  for (bool more = blockSize > 0; more;) {
    auto *block = printer::freeBlock();
    if (!block) break;  // the upload ended
    memcpy(block->data(), start, extra);
    block->size = std::exchange(extra, 0);
    while (more && block->size < blockSize) {
      const int got = read(reinterpret_cast<char *>(block->data()) + block->size, blockSize - block->size);
      if (got < 0) {
        printer::add(block);
        printer::cancelUpload("The connection was lost");
        return printer::uploadResult();
      }
      block->size += got;
      more = got > 0;
    }
    printer::add(block);
  }
  printer::finishUpload(print);
  return printer::uploadResult();
}

static std::string receiveUpload(httpd_req_t *request) {
  FastReceive receive(httpd_req_to_sockfd(request));
  auto body = [request, &receive, left = request->content_len](char *to, size_t size) mutable {
    if (!left) return 0;
    const int64_t since = esp_timer_get_time();
    int got;
    do got = httpd_req_recv(request, to, std::min(size, left));  // waits for 5 s
    while (got == HTTPD_SOCK_ERR_TIMEOUT && esp_timer_get_time() - since < marlink::UPLOAD_PATIENCE_MS * 1000LL);
    if (got > 0) {
      left -= got;
      receive.read(got);
    }
    return got ? got : HTTPD_SOCK_ERR_FAIL;  // the client closed the connection too early
  };
  const std::string type = header(request, "Content-Type");
  const size_t boundary = type.find("boundary=");
  if (boundary == type.npos)
    return pass(queryValue(request, "name"), request->content_len, queryValue(request, "print") == "1", body);

  std::string mark = type.substr(boundary + 9);
  mark = mark.substr(0, mark.find(';'));
  if (mark.size() > 1 && mark.front() == '"') mark = mark.substr(1, mark.size() - 2);
  const auto form = std::make_unique<marlink::Multipart<decltype(body), marlink::Block::MAX_DATA>>(body, mark);
  if (!form->findFile()) return "There is no file in the request";
  return pass(form->filename, request->content_len, form->print, [&form](char *to, size_t size) { return form->read(to, size); });
}

static void answerUpload(httpd_req_t *request) {
  const int64_t start = esp_timer_get_time();
  const std::string error = receiveUpload(request);
  const uint32_t milliseconds = (esp_timer_get_time() - start) / 1000;
  marlink::Json json;
  json.open('{');
  json.key("error");
  json.value(error);
  json.key("milliseconds");
  json.value(milliseconds);
  json.close('}');
  if (!error.empty()) {
    httpd_resp_set_status(request, "409 Conflict");
    httpd_resp_set_hdr(request, "Connection", "close");
  } else
    httpd_resp_set_status(request, "201 Created");  // what OctoPrint answers
  httpd_resp_set_type(request, "application/json");
  uploading = false;  // before the answer: the next file comes right after it
  httpd_resp_send(request, json.str().data(), json.str().size());
  if (!error.empty()) {
    // The rest of the file is still on its way. Closing now would make the client miss the answer, so read on until it
    // stops, but not for long.
    constexpr size_t SIZE = 1024;
    const std::unique_ptr<char[]> rest(new (std::nothrow) char[SIZE]);
    const int64_t end = esp_timer_get_time() + 5'000'000;
    while (rest && esp_timer_get_time() < end && httpd_req_recv(request, rest.get(), SIZE) > 0) {}
    httpd_sess_trigger_close(server, httpd_req_to_sockfd(request));
  }
  httpd_req_async_handler_complete(request);
}

static void uploadTask(void *argument) {
  answerUpload(static_cast<httpd_req_t *>(argument));  // a function of its own: vTaskDelete() does not free what is still in use here
  uploadStackLeft = uxTaskGetStackHighWaterMark(nullptr);
  vTaskDelete(nullptr);
}

// A file as the request's body: curl --data-binary @part.gcode "http://marlink.local/upload?name=part.gcode&print=1"
static esp_err_t upload(httpd_req_t *request) {
  if (foreign(request)) return refuse(request, "Not from this page");
  if (uploading.exchange(true)) return refuse(request, "Another upload is running");
  httpd_req_t *async;
  if (httpd_req_async_handler_begin(request, &async) == ESP_OK) {
    if (xTaskCreatePinnedToCore(uploadTask, "upload", 4096, async, 4, nullptr, 1) == pdPASS) return ESP_OK;
    httpd_req_async_handler_complete(async);
  }
  uploading = false;
  return refuse(request, "Out of memory");
}

// OctoPrint's API, except for the upload of files.
template <httpd_method_t method>
static esp_err_t octoprint(httpd_req_t *request) {
  constexpr bool post = method == HTTP_POST;
  if (post && foreign(request)) return refuse(request, "Not from this page");
  if (request->content_len > 1024) return refuse(request, "Too long");
  std::string body(request->content_len, '\0');
  for (size_t have = 0; have < body.size();) {
    const int got = httpd_req_recv(request, body.data() + have, body.size() - have);
    if (got <= 0) return ESP_FAIL;
    have += got;
  }
  const std::string_view uri = request->uri;
  const auto response = printer::octoprint(post ? "POST" : "GET", uri.substr(0, uri.find('?')), body);
  const std::string status = std::to_string(response.status);
  httpd_resp_set_status(request, status.c_str());
  if (!response.location.empty()) httpd_resp_set_hdr(request, "Location", response.location.c_str());
  httpd_resp_set_type(request, "application/json");
  guard::served();
  return httpd_resp_send(request, response.json.data(), response.json.size());
}

static void route(const char *path, httpd_method_t method, esp_err_t (*handler)(httpd_req_t *), bool webSocket = false) {
  httpd_uri_t uri = {};
  uri.uri = path;
  uri.method = method;
  uri.handler = handler;
  if (webSocket) {
    uri.is_websocket = true;
    uri.ws_pre_handshake_cb = beforeSocket;
    uri.ws_post_handshake_cb = afterSocket;
  }
  ESP_ERROR_CHECK(httpd_register_uri_handler(server, &uri));
}

// curl, and slicers that use it, send the headers of a big upload and wait up to a second for "100 Continue". The
// server calls a handler only once the body arrives, so this answers earlier, where the headers are read.
struct Headers {
  std::string end;  // the last bytes, since what I look for may come in two pieces
  bool expects = false;
};
static Headers allHeaders[CONFIG_LWIP_MAX_SOCKETS];
static Headers &headersOf(int socket) { return allHeaders[socket - LWIP_SOCKET_OFFSET]; }  // the numbers below are for files
constexpr size_t PARSER_READS = 128;  // the server reads headers in pieces of this size. File data comes in bigger ones

static int receive(httpd_handle_t, int socket, char *to, size_t size, int flags) {
  const int got = recv(socket, to, size, flags);
  if (got < 0) return errno == EAGAIN || errno == EINTR ? HTTPD_SOCK_ERR_TIMEOUT : HTTPD_SOCK_ERR_FAIL;
  if (size > PARSER_READS) return got;
  constexpr std::string_view EXPECTATION = "100-continue", END = "\r\n\r\n", ANSWER = "HTTP/1.1 100 Continue\r\n\r\n";
  auto &headers = headersOf(socket);
  headers.end.append(to, got);
  if (headers.end.find(EXPECTATION) != std::string::npos) headers.expects = true;
  headers.end.erase(0, headers.end.size() - std::min(headers.end.size(), EXPECTATION.size()));
  if (std::string_view(headers.end).substr(headers.end.size() - std::min(headers.end.size(), END.size())) == END) {
    if (headers.expects) send(socket, ANSWER.data(), ANSWER.size(), 0);
    headers = {};
  }
  return got;
}

static esp_err_t onOpen(httpd_handle_t server, int socket) {
  headersOf(socket) = {};
  return httpd_sess_set_recv_override(server, socket, receive);
}

void start() {
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.max_open_sockets = MAX_CLIENTS;
  config.lru_purge_enable = true;
  config.open_fn = onOpen;
  config.uri_match_fn = httpd_uri_match_wildcard;
  config.max_uri_handlers = 16;
  config.stack_size = 6144;
  config.send_wait_timeout = 2;  // a client that went away must not hold up the others for long
  ESP_ERROR_CHECK(httpd_start(&server, &config));
  route("/", HTTP_GET, page);
  route("/ws", HTTP_GET, socket, true);
  route("/device", HTTP_GET, device);
  route("/before", HTTP_GET, before);
  route("/networks", HTTP_GET, networks);
  httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, notFound);
  route("/update", HTTP_POST, update);
  route("/upload", HTTP_POST, upload);
  route("/api/files/local", HTTP_POST, upload);
  for (const auto path : {"/api/*", "//api/*", "/plugin/*"}) {
    route(path, HTTP_GET, octoprint<HTTP_GET>);
    route(path, HTTP_POST, octoprint<HTTP_POST>);
  }
}

// Messages on their way to the clients. The server's own queue is short, so one job there sends all of them.
static std::mutex outboxLock;
static marlink::Outbox outbox(16 * 1024);
static bool sending = false;  // that job is waiting or running

static void sendToAll(std::string &text) {
  int sockets[MAX_CLIENTS];
  size_t count = MAX_CLIENTS;
  if (httpd_get_client_list(server, &count, sockets) != ESP_OK) return;
  httpd_ws_frame_t frame = {};
  frame.type = HTTPD_WS_TYPE_TEXT;
  frame.payload = reinterpret_cast<uint8_t *>(text.data());
  frame.len = text.size();
  for (size_t i = 0; i < count; i++)
    if (httpd_ws_get_fd_info(server, sockets[i]) == HTTPD_WS_CLIENT_WEBSOCKET &&
        httpd_ws_send_frame_async(server, sockets[i], &frame) != ESP_OK)
      // For example a phone that went to sleep. The server closes it later: until then, no message may wait for it again.
      shutdown(sockets[i], SHUT_RDWR);
}

// Runs in the web server's task, the only one that writes to these sockets.
static void sendOutbox(void *) {
  for (;;) {
    std::string text;
    {
      const std::lock_guard lock(outboxLock);
      if (outbox.empty()) {
        sending = false;
        return;
      }
      text = outbox.next();
    }
    sendToAll(text);
  }
}

void broadcast(const std::string &text) {
  if (!server) return;
  const std::lock_guard lock(outboxLock);
  outbox.add(text);
  if (!sending) sending = httpd_queue_work(server, sendOutbox, nullptr) == ESP_OK;
}

}  // namespace web
