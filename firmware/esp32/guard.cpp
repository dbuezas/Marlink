#include "guard.hpp"

#include <atomic>

#include "blackbox.hpp"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "wifi.hpp"

namespace guard {

constexpr int64_t SECOND = 1000000;
constexpr int64_t PROVE_AFTER = 60 * SECOND;       // a firmware on trial must run this long
constexpr int64_t PROVE_BEFORE = 5 * 60 * SECOND;  // and be reached by this time
constexpr int64_t SETUP_AFTER = 5 * 60 * SECOND;   // without the network since the start: ask for another one
constexpr int64_t OFFLINE_LIMIT = 10 * 60 * SECOND;

static std::atomic<bool> reached{false};

// The bootloader's record is the only place that knows it.
bool onTrial() {
  esp_ota_img_states_t state;
  return esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
         state == ESP_OTA_IMG_PENDING_VERIFY;
}

void giveUp() {
  blackbox::add(onTrial() ? "! Back to the previous firmware: nobody reached this one" : "! No WiFi for long");
  if (onTrial()) esp_ota_mark_app_invalid_rollback_and_reboot();
  esp_restart();
}

static void watch(void *) {
  int64_t onlineAt = 0;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(1000));
    const int64_t now = esp_timer_get_time();
    if (wifi::online()) onlineAt = now;
    if (onTrial()) {
      // Proven: it ran for a while, and somebody could reach it over the network, which is all an update needs.
      if (now > PROVE_AFTER && reached && wifi::online())
        esp_ota_mark_app_valid_cancel_rollback();
      else if (now > PROVE_BEFORE)
        giveUp();
    } else if (!onlineAt && now > SETUP_AFTER)
      wifi::restartIntoSetup();
    // Reconnecting did not help for long: start from zero. A print from the SD card does not notice.
    if (now - onlineAt > OFFLINE_LIMIT) giveUp();
  }
}

void start() { xTaskCreate(watch, "guard", 2560, nullptr, 10, nullptr); }
void served() { reached = true; }

}  // namespace guard
