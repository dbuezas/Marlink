#include "web.hpp"

#include <algorithm>
#include <cstring>
#include <memory>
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

namespace web {

static httpd_handle_t server;
static Events events;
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
    events.connected();
    return ESP_OK;
  }
  httpd_ws_frame_t frame = {};
  if (const auto error = httpd_ws_recv_frame(request, &frame, 0); error != ESP_OK) return error;
  if (frame.len > MAX_MESSAGE) return ESP_FAIL;
  std::string text(frame.len, '\0');
  frame.payload = reinterpret_cast<uint8_t *>(text.data());
  if (frame.len)
    if (const auto error = httpd_ws_recv_frame(request, &frame, frame.len); error != ESP_OK) return error;
  if (frame.type == HTTPD_WS_TYPE_TEXT) events.message(std::move(text));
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

static void route(const char *path, httpd_method_t method, esp_err_t (*handler)(httpd_req_t *), bool webSocket = false) {
  httpd_uri_t uri = {};
  uri.uri = path;
  uri.method = method;
  uri.handler = handler;
  uri.is_websocket = webSocket;
  ESP_ERROR_CHECK(httpd_register_uri_handler(server, &uri));
}

void start(Events handlers) {
  events = std::move(handlers);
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
}

// Runs in the web server's task, the only one that writes to sockets.
static void sendToAll(void *argument) {
  const std::unique_ptr<std::string> text(static_cast<std::string *>(argument));
  int sockets[MAX_CLIENTS];
  size_t count = MAX_CLIENTS;
  if (httpd_get_client_list(server, &count, sockets) != ESP_OK) return;
  httpd_ws_frame_t frame = {};
  frame.type = HTTPD_WS_TYPE_TEXT;
  frame.payload = reinterpret_cast<uint8_t *>(text->data());
  frame.len = text->size();
  for (size_t i = 0; i < count; i++)
    if (httpd_ws_get_fd_info(server, sockets[i]) == HTTPD_WS_CLIENT_WEBSOCKET &&
        httpd_ws_send_frame_async(server, sockets[i], &frame) != ESP_OK)
      httpd_sess_trigger_close(server, sockets[i]);
}

void broadcast(const std::string &text) {
  if (!server) return;
  auto *copy = new std::string(text);
  if (httpd_queue_work(server, sendToAll, copy) != ESP_OK) delete copy;
}

}  // namespace web
