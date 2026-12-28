#include "wifi.hpp"

#include <algorithm>
#include <cstring>

#include "../Configuration.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mdns.h"
#include "nvs_flash.h"

namespace wifi {

static void onDisconnected(void *, esp_event_base_t, int32_t, void *) { esp_wifi_connect(); }

template <size_t N>
static void copy(uint8_t (&to)[N], std::string_view from) {
  memcpy(to, from.data(), std::min(from.size(), N));
}

bool start() {
  esp_err_t error = nvs_flash_init();
  if (error == ESP_ERR_NVS_NO_FREE_PAGES || error == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_ERROR_CHECK(nvs_flash_erase());
    error = nvs_flash_init();
  }
  ESP_ERROR_CHECK(error);
  ESP_ERROR_CHECK(esp_netif_init());
  ESP_ERROR_CHECK(esp_event_loop_create_default());

  wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&init));

  // The WiFi driver keeps the network settings in flash by itself: they are stored only there.
  wifi_config_t config = {};
  ESP_ERROR_CHECK(esp_wifi_get_config(WIFI_IF_STA, &config));
  const bool setup = !config.sta.ssid[0];
  if (setup) {
    esp_netif_create_default_wifi_ap();
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    config = {};
    copy(config.ap.ssid, DEVICE_NAME);
    config.ap.max_connection = 4;
    config.ap.authmode = WIFI_AUTH_OPEN;
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &config));
    ESP_ERROR_CHECK(esp_wifi_start());
  } else {
    auto *station = esp_netif_create_default_wifi_sta();
    esp_netif_set_hostname(station, DEVICE_NAME);
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, onDisconnected, nullptr));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
    esp_wifi_connect();
  }
  ESP_ERROR_CHECK(mdns_init());
  ESP_ERROR_CHECK(mdns_hostname_set(DEVICE_NAME));
  mdns_service_add(nullptr, "_http", "_tcp", 80, nullptr, 0);
  return setup;
}

void configure(std::string_view name, std::string_view password) {
  wifi_config_t config = {};
  copy(config.sta.ssid, name);
  copy(config.sta.password, password);
  // APSTA: the settings of a station can only be set while there is one.
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
  ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_FLASH));
  if (esp_wifi_set_config(WIFI_IF_STA, &config) != ESP_OK) return;
  vTaskDelay(pdMS_TO_TICKS(500));  // let the browser get its last answers
  esp_restart();
}

}  // namespace wifi
