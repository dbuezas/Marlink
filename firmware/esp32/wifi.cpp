#include "wifi.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>

#include "../Configuration.h"
#include "../core/portal.hpp"
#include "esp_attr.h"
#include "esp_event.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "guard.hpp"
#include "lwip/sockets.h"
#include "mdns.h"
#include "nvs.h"
#include "nvs_flash.h"

namespace wifi {

std::string deviceId() {
  uint8_t mac[6];
  ESP_ERROR_CHECK(esp_read_mac(mac, ESP_MAC_WIFI_STA));
  char id[37];
  snprintf(id, sizeof id, "6d61726c-696e-4b00-8000-%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  return id;
}

static std::atomic<bool> isOnline{false};
bool online() { return isOnline; }

// Survives a restart, but not a power cut: then it is some other number.
constexpr uint32_t SETUP_WANTED = 0x5E709A3D;
RTC_NOINIT_ATTR static uint32_t nextStart;
static bool lost = false;
static std::atomic<bool> configuring{false};
bool lostNetwork() { return lost; }
void restartIntoSetup() {
  nextStart = SETUP_WANTED;
  esp_restart();
}

// Each try looks on all channels, and meanwhile the phones on this one hear nothing. So seldom while there are any.
static void lookForSaved(void *) {
  for (uint32_t round = 1;; round++) {
    vTaskDelay(pdMS_TO_TICKS(30000));
    if (configuring) continue;
    wifi_sta_list_t phones = {};
    esp_wifi_ap_get_sta_list(&phones);
    if (!phones.num || round % 10 == 0) esp_wifi_connect();
  }
}
static void onSavedIsBack(void *, esp_event_base_t, int32_t, void *) {
  if (!configuring) esp_restart();
}

static void onDisconnected(void *, esp_event_base_t, int32_t, void *) {
  isOnline = false;
  esp_wifi_connect();
}
static void onAddress(void *, esp_event_base_t, int32_t, void *) { isOnline = true; }

template <size_t N>
static void copy(uint8_t (&to)[N], std::string_view from) {
  memcpy(to, from.data(), std::min(from.size(), N));
}

// Coming from ESP3D: take over its WiFi network, so nobody has to type it again. ESP3D keeps its settings in one
// block, at fixed places (esp3d_defines.h: ESP_STA_SSID, ESP_STA_PASSWORD, ESP_SETTINGS_VERSION).
constexpr size_t ESP3D_SSID = 1, ESP3D_PASSWORD = 34, ESP3D_VERSION = 168;
static bool fromEsp3d(wifi_config_t &config) {
  nvs_handle_t storage;
  if (nvs_open("eeprom", NVS_READONLY, &storage) != ESP_OK) return false;
  std::vector<char> settings(2048);  // the last byte stays 0
  char *const block = settings.data();
  size_t size = settings.size() - 1;
  const bool found = nvs_get_blob(storage, "eeprom", block, &size) == ESP_OK;
  nvs_close(storage);
  const char *name = block + ESP3D_SSID, *password = block + ESP3D_PASSWORD, *version = block + ESP3D_VERSION;
  if (!found || strncmp(version, "ESP3D", 5) || !*name) return false;
  copy(config.sta.ssid, {name, strnlen(name, 32)});
  copy(config.sta.password, {password, strnlen(password, 64)});
  memset(block, 0, settings.size());
  return true;
}

static bool builtIn([[maybe_unused]] wifi_config_t &config) {
#ifdef WIFI_NAME
  copy(config.sta.ssid, WIFI_NAME);
  copy(config.sta.password, WIFI_PASSWORD);
  return true;
#else
  return false;
#endif
}

static std::string inReach;
const std::string &networks() { return inReach; }

static void findNetworks() {
  marlink::Networks networks;
  uint16_t count = 0;
  if (esp_wifi_scan_start(nullptr, true) == ESP_OK) esp_wifi_scan_get_ap_num(&count);
  std::vector<wifi_ap_record_t> found(std::min<uint16_t>(count, 32));
  count = found.size();
  if (count && esp_wifi_scan_get_ap_records(&count, found.data()) == ESP_OK)
    for (const auto &ap : found)
      networks.add(reinterpret_cast<const char *>(ap.ssid), ap.rssi, ap.authmode != WIFI_AUTH_OPEN);
  inReach = networks.json(DEVICE_NAME);
}

// Every name leads here, so phones open the page by themselves.
static void answerNames(void *) {
  const int port = socket(AF_INET, SOCK_DGRAM, 0);
  sockaddr_in address = {};
  address.sin_family = AF_INET;
  address.sin_port = htons(53);
  bind(port, reinterpret_cast<sockaddr *>(&address), sizeof address);
  std::vector<uint8_t> packet(512);
  for (;;) {
    sockaddr_in from;
    socklen_t length = sizeof from;
    const int got = recvfrom(port, packet.data(), packet.size(), 0, reinterpret_cast<sockaddr *>(&from), &length);
    if (got < 0) vTaskDelay(pdMS_TO_TICKS(100));
    const size_t size = marlink::answerDns(packet.data(), std::max(got, 0), packet.size(), {192, 168, 4, 1});
    if (size) sendto(port, packet.data(), size, 0, reinterpret_cast<sockaddr *>(&from), length);
  }
}

bool start() {
  esp_err_t error = nvs_flash_init();
  if (error == ESP_ERR_NVS_NO_FREE_PAGES || error == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    // Erasing would also lose the settings the previous firmware needs.
    if (guard::onTrial()) guard::giveUp();
    ESP_ERROR_CHECK(nvs_flash_erase());
    error = nvs_flash_init();
  }
  ESP_ERROR_CHECK(error);
  ESP_ERROR_CHECK(esp_netif_init());
  ESP_ERROR_CHECK(esp_event_loop_create_default());

  wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&init));

  // The WiFi driver keeps the network settings in flash by itself: they are stored only there.
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
  wifi_config_t config = {};
  ESP_ERROR_CHECK(esp_wifi_get_config(WIFI_IF_STA, &config));
  if (!config.sta.ssid[0] && (fromEsp3d(config) || builtIn(config))) {
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &config));
  }
  lost = config.sta.ssid[0] && nextStart == SETUP_WANTED;
  nextStart = 0;
  const bool setup = !config.sta.ssid[0] || lost;
  if (setup) {
    const wifi_config_t saved = config;
    esp_netif_create_default_wifi_ap();
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_start());
    findNetworks();
    ESP_ERROR_CHECK(esp_wifi_stop());
    ESP_ERROR_CHECK(esp_wifi_set_mode(lost ? WIFI_MODE_APSTA : WIFI_MODE_AP));
    config = {};
    copy(config.ap.ssid, DEVICE_NAME);
    config.ap.max_connection = 4;
    config.ap.authmode = WIFI_AUTH_OPEN;
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &config));
    if (lost) {
      esp_netif_create_default_wifi_sta();
      wifi_config_t station = saved;
      ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &station));
      ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, onSavedIsBack, nullptr));
    }
    ESP_ERROR_CHECK(esp_wifi_start());
    if (lost) xTaskCreate(lookForSaved, "saved", 3072, nullptr, 4, nullptr);
    xTaskCreate(answerNames, "names", 3072, nullptr, 4, nullptr);
    isOnline = true;
  } else {
    auto *station = esp_netif_create_default_wifi_sta();
    esp_netif_set_hostname(station, DEVICE_NAME);
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, onDisconnected, nullptr));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, onAddress, nullptr));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
    esp_wifi_connect();
  }
  ESP_ERROR_CHECK(mdns_init());
  ESP_ERROR_CHECK(mdns_hostname_set(DEVICE_NAME));
  mdns_service_add(nullptr, "_http", "_tcp", 80, nullptr, 0);
  // Home Assistant finds OctoPrint this way, and offers to add it.
  const std::string id = deviceId();
  mdns_txt_item_t text[] = {{"path", "/"}, {"uuid", id.c_str()}, {"api", "0.1"}, {"version", "1.10.0"}};
  mdns_service_add("Marlink", "_octoprint", "_tcp", 80, text, std::size(text));
  return setup;
}

void configure(std::string_view name, std::string_view password) {
  configuring = true;
  if (lost) {  // it may be trying to join the saved one, and the settings cannot change during that
    esp_wifi_disconnect();
    vTaskDelay(pdMS_TO_TICKS(200));
  }
  wifi_config_t config = {};
  copy(config.sta.ssid, name);
  copy(config.sta.password, password);
  // APSTA: the settings of a station can only be set while there is one.
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
  const bool accepted = esp_wifi_set_config(WIFI_IF_STA, &config) == ESP_OK;
  static const EventGroupHandle_t joined = xEventGroupCreate();
  const auto onJoined = [](void *, esp_event_base_t, int32_t, void *) { xEventGroupSetBits(joined, 1); };
  const auto onRefused = [](void *, esp_event_base_t, int32_t, void *) { esp_wifi_connect(); };  // the first try often fails
  esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_CONNECTED, onJoined, nullptr);
  esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, onRefused, nullptr);
  if (accepted) {
    esp_wifi_connect();
    if (xEventGroupWaitBits(joined, 1, pdFALSE, pdFALSE, pdMS_TO_TICKS(15000))) {
      ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_FLASH));
      ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &config));
      lost = false;
    }
  }
  vTaskDelay(pdMS_TO_TICKS(500));  // let the browser get its last answers
  if (lost) restartIntoSetup();  // to ask again at once
  esp_restart();
}

}  // namespace wifi
