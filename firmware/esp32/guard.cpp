#include "guard.hpp"

#include <atomic>

#include "blackbox.hpp"
#include "esp_attr.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "wifi.hpp"

namespace guard {

constexpr int64_t SECOND = 1000000;
constexpr int64_t PROVE_BEFORE = 5 * 60 * SECOND;  // a firmware on trial must be reached by this time
constexpr int64_t STABLE_AFTER = 60 * SECOND;      // a crash before this is one more in a row
constexpr uint32_t MOST_CRASHES = 5;
constexpr int64_t OFFLINE_LIMIT = 10 * 60 * SECOND;

static std::atomic<bool> reached{false};
// Crashes in a row. This memory survives a crash, but not a power cut: turning the printer on and off never counts.
RTC_NOINIT_ATTR static uint32_t crashes;
static bool looping = false;

static bool crashed() {
  switch (esp_reset_reason()) {
    case ESP_RST_PANIC:
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return true;
    default: return false;
  }
}

// The bootloader's record is the only place that knows it.
bool onTrial() {
  esp_ota_img_states_t state;
  return esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
         state == ESP_OTA_IMG_PENDING_VERIFY;
}

static void leave(void *) {
  if (looping || onTrial()) esp_ota_mark_app_invalid_rollback_and_reboot();
  esp_restart();
}

void giveUp(std::string_view why) {
  blackbox::add("! " + std::string(why));
  // A restart also stops the WiFi, on the stack of the task that asks for it. So that one gets a large stack, which
  // takes no memory until then. Without memory for it, this task must do.
  if (xTaskCreate(leave, "leave", 4096, nullptr, 10, nullptr) != pdPASS) leave(nullptr);
  for (;;) vTaskDelay(portMAX_DELAY);
}

static void watch(void *) {
  int64_t onlineAt = 0;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(1000));
    const int64_t now = esp_timer_get_time();
    if (wifi::online()) onlineAt = now;
    if (onTrial()) {
      // Proven: somebody reached it over the network, which is all an update needs. Do not wait longer: without this,
      // turning the printer off brings the previous firmware back.
      if (reached && wifi::online())
        esp_ota_mark_app_valid_cancel_rollback();
      else if (now > PROVE_BEFORE)
        giveUp("Back to the previous firmware: nobody reached this one");
    }
    if (now > STABLE_AFTER) crashes = 0;
    // Reconnecting did not help for long: start from zero. A print from the SD card does not notice.
    if (now - onlineAt > OFFLINE_LIMIT) giveUp("No WiFi for long");
  }
}

void start() {
  crashes = crashed() ? crashes + 1 : 0;
  // Exactly that many: if there is nothing to go back to, do not look for it at every start.
  looping = crashes == MOST_CRASHES && esp_ota_check_rollback_is_possible();
  if (looping) giveUp("Back to the previous firmware: this one crashed 5 times in a row");
  xTaskCreate(watch, "guard", 2560, nullptr, 10, nullptr);
}
void served() { reached = true; }

}  // namespace guard
