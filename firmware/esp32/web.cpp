#include "web.hpp"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string_view>

#include "../core/generated/page.hpp"
#include "../core/json.hpp"
#include "esp_app_desc.h"
#include "esp_http_server.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "guard.hpp"
#include "printer.hpp"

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

static esp_err_t socket(httpd_req_t *request) {
  if (request->method == HTTP_GET) {
    if (foreign(request)) return ESP_FAIL;
    guard::served();
    printer::clientConnected();
    return ESP_OK;
  }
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

// How the device itself is doing.
static esp_err_t device(httpd_req_t *request) {
  marlink::Json json;
  json.open('{');
  json.key("built");
  json.value(std::string_view(std::string(esp_app_get_description()->date) + " " + esp_app_get_description()->time));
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
  json.close('}');
  httpd_resp_set_type(request, "application/json");
  guard::served();
  return httpd_resp_send(request, json.str().data(), json.str().size());
}

static esp_err_t refuse(httpd_req_t *request, const char *reason) {
  httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, reason);
  return ESP_FAIL;  // closes the connection: the rest of the upload is of no use
}

// A new firmware as the request's body: curl --data-binary @firmware.bin http://marlink.local/update
// With /update?other it also takes firmware that is not Marlink, for example to go back to ESP3D.
static esp_err_t update(httpd_req_t *request) {
  if (foreign(request)) return refuse(request, "Not from this page");
  // While this firmware is on trial, the other slot holds the only one known to work.
  if (guard::onTrial()) return refuse(request, "The last update is not confirmed yet, try again in a minute");
  const esp_partition_t *slot = esp_ota_get_next_update_partition(nullptr);
  if (!slot || !request->content_len || request->content_len > slot->size) return refuse(request, "Wrong size");
  esp_ota_handle_t handle;
  if (esp_ota_begin(slot, OTA_WITH_SEQUENTIAL_WRITES, &handle) != ESP_OK) return refuse(request, "Cannot write");
  static char data[4096];
  for (size_t left = request->content_len; left;) {
    const int size = httpd_req_recv(request, data, std::min(left, sizeof data));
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
  httpd_resp_sendstr(request, "Restarting with the new firmware\n");
  vTaskDelay(pdMS_TO_TICKS(500));
  esp_restart();
}

// ---- Uploads to the printer ----

// One at a time, in a task of its own, so that the dashboard goes on meanwhile.
static std::atomic<bool> uploading{false};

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

static std::string receiveUpload(httpd_req_t *request) {
  const std::string name = queryValue(request, "name");
  const size_t blockSize = printer::startUpload(name, request->content_len, queryValue(request, "print") == "1");
  for (size_t left = request->content_len; blockSize && left;) {
    auto *block = printer::freeBlock();
    if (!block) break;  // the upload ended
    while (block->size < blockSize && left) {
      const int size =
          httpd_req_recv(request, reinterpret_cast<char *>(block->data()) + block->size, std::min(blockSize - block->size, left));
      if (size == HTTPD_SOCK_ERR_TIMEOUT && block->size) break;  // a slow client: pass on what there is
      if (size <= 0) {
        printer::add(block);
        printer::cancelUpload("The connection was lost");
        return printer::uploadResult();
      }
      block->size += size;
      left -= size;
    }
    printer::add(block);
  }
  printer::finishUpload();
  return printer::uploadResult();
}

static void uploadTask(void *argument) {
  auto *request = static_cast<httpd_req_t *>(argument);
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
  }
  httpd_resp_set_type(request, "application/json");
  httpd_resp_send(request, json.str().data(), json.str().size());
  // After an error the rest of the file may still be on its way: it must not be read as the next request.
  if (!error.empty()) httpd_sess_trigger_close(server, httpd_req_to_sockfd(request));
  httpd_req_async_handler_complete(request);
  uploading = false;
  vTaskDelete(nullptr);
}

// A file as the request's body: curl --data-binary @part.gcode "http://marlink.local/upload?name=part.gcode&print=1"
static esp_err_t upload(httpd_req_t *request) {
  if (foreign(request)) return refuse(request, "Not from this page");
  if (uploading.exchange(true)) return refuse(request, "Another upload is running");
  httpd_req_t *async;
  if (httpd_req_async_handler_begin(request, &async) == ESP_OK) {
    if (xTaskCreatePinnedToCore(uploadTask, "upload", 5120, async, 4, nullptr, 1) == pdPASS) return ESP_OK;
    httpd_req_async_handler_complete(async);
  }
  uploading = false;
  return refuse(request, "Out of memory");
}

static void route(const char *path, httpd_method_t method, esp_err_t (*handler)(httpd_req_t *), bool webSocket = false) {
  httpd_uri_t uri = {};
  uri.uri = path;
  uri.method = method;
  uri.handler = handler;
  uri.is_websocket = webSocket;
  ESP_ERROR_CHECK(httpd_register_uri_handler(server, &uri));
}

void start() {
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.max_open_sockets = MAX_CLIENTS;
  config.lru_purge_enable = true;
  config.stack_size = 6144;
  config.send_wait_timeout = 2;  // a client that went away must not hold up the others for long
  ESP_ERROR_CHECK(httpd_start(&server, &config));
  route("/", HTTP_GET, page);
  route("/ws", HTTP_GET, socket, true);
  route("/device", HTTP_GET, device);
  route("/update", HTTP_POST, update);
  route("/upload", HTTP_POST, upload);
}

// Messages on their way to the clients. The server's own queue is short, so one job there sends all of them.
static std::mutex outboxLock;
static std::deque<std::string> outbox;
static bool sending = false;  // that job is waiting or running
constexpr size_t MAX_OUTBOX = 300;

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
      httpd_sess_trigger_close(server, sockets[i]);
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
      text = std::move(outbox.front());
      outbox.pop_front();
    }
    sendToAll(text);
  }
}

void broadcast(const std::string &text) {
  if (!server) return;
  const std::lock_guard lock(outboxLock);
  if (outbox.size() < MAX_OUTBOX) outbox.push_back(text);
  if (!sending) sending = httpd_queue_work(server, sendOutbox, nullptr) == ESP_OK;
}

}  // namespace web
