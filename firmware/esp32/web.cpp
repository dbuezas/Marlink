#include "web.hpp"

#include <memory>
#include <string_view>

#include "esp_http_server.h"

extern const char pageStart[] asm("_binary_index_html_gz_start");
extern const char pageEnd[] asm("_binary_index_html_gz_end");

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

static esp_err_t page(httpd_req_t *request) {
  httpd_resp_set_type(request, "text/html");
  httpd_resp_set_hdr(request, "Content-Encoding", "gzip");
  httpd_resp_set_hdr(request, "Cache-Control", "no-cache");
  return httpd_resp_send(request, pageStart, pageEnd - pageStart);
}

static esp_err_t socket(httpd_req_t *request) {
  if (request->method == HTTP_GET) {
    // Browsers let any web site open a WebSocket to any address, and always say which site it was.
    // Only my own page may control the printer.
    const std::string origin = header(request, "Origin");
    if (!origin.empty() && origin != "http://" + header(request, "Host")) return ESP_FAIL;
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

void start(Events handlers) {
  events = std::move(handlers);
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.max_open_sockets = MAX_CLIENTS;
  config.lru_purge_enable = true;
  config.stack_size = 6144;
  config.send_wait_timeout = 2;  // a client that went away must not hold up the others for long
  ESP_ERROR_CHECK(httpd_start(&server, &config));
  const httpd_uri_t root = {.uri = "/", .method = HTTP_GET, .handler = page, .user_ctx = nullptr,
                            .is_websocket = false, .handle_ws_control_frames = false, .supported_subprotocol = nullptr};
  const httpd_uri_t ws = {.uri = "/ws", .method = HTTP_GET, .handler = socket, .user_ctx = nullptr,
                          .is_websocket = true, .handle_ws_control_frames = false, .supported_subprotocol = nullptr};
  ESP_ERROR_CHECK(httpd_register_uri_handler(server, &root));
  ESP_ERROR_CHECK(httpd_register_uri_handler(server, &ws));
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
