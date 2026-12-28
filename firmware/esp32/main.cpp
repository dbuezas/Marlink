// Marlink on an ESP32: connects the core to the serial port, the web server and WiFi.
#include <memory>

#include "../core/marlink.hpp"
#include "driver/uart.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "guard.hpp"
#include "pins.hpp"
#include "web.hpp"
#include "wifi.hpp"

static constexpr auto PORT = uart_port_t(board::pins.uart);
static constexpr uint32_t BAUD_RATES[] = {PRINTER_BAUD_RATES};

struct Board : marlink::Platform {
  size_t rate = 0;
  void serialWrite(std::string_view data) override { uart_write_bytes(PORT, data.data(), data.size()); }
  void nextBaudRate() override {
    rate = (rate + 1) % std::size(BAUD_RATES);
    uart_wait_tx_done(PORT, pdMS_TO_TICKS(100));
    uart_set_baudrate(PORT, BAUD_RATES[rate]);
    uart_flush_input(PORT);
  }
  void broadcast(const std::string &json) override { web::broadcast(json); }
  void setWifi(std::string_view name, std::string_view password) override { wifi::configure(name, password); }
};

static void startSerial() {
  uart_config_t config = {};
  config.baud_rate = BAUD_RATES[0];
  config.data_bits = UART_DATA_8_BITS;
  config.parity = UART_PARITY_DISABLE;
  config.stop_bits = UART_STOP_BITS_1;
  config.source_clk = UART_SCLK_DEFAULT;
  // At 1 Mbaud and more, long answers lost bytes with a smaller buffer or with the default FIFO threshold (120).
  ESP_ERROR_CHECK(uart_driver_install(PORT, 4096, 4096, 0, nullptr, 0));
  ESP_ERROR_CHECK(uart_param_config(PORT, &config));
  ESP_ERROR_CHECK(uart_set_pin(PORT, board::pins.tx, board::pins.rx, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
  ESP_ERROR_CHECK(uart_set_rx_full_threshold(PORT, 64));
}

// From the web server's task to the core's.
static QueueHandle_t inbox;
static void post(std::string message) {
  auto *item = new std::string(std::move(message));
  if (xQueueSend(inbox, &item, pdMS_TO_TICKS(200)) != pdTRUE) delete item;
}

// Only this task touches the core.
static void coreTask(void *setup) {
  static Board board;
  static marlink::Marlink core(board, setup != nullptr);
  static char data[1024];
  for (;;) {
    const int size = uart_read_bytes(PORT, data, 1, pdMS_TO_TICKS(10));
    if (size > 0) {
      size_t waiting = 0;
      uart_get_buffered_data_len(PORT, &waiting);
      const int more = uart_read_bytes(PORT, data + 1, std::min(waiting, sizeof data - 1), 0);
      core.onSerial({data, size_t(1 + std::max(more, 0))});
    }
    std::string *item;
    while (xQueueReceive(inbox, &item, 0) == pdTRUE) {
      const std::unique_ptr<std::string> message(item);
      if (message->empty())
        core.onClientConnected();
      else
        core.onClientMessage(*message);
    }
    core.tick(uint32_t(esp_timer_get_time() / 1000));
  }
}

extern "C" void app_main() {
  guard::start();
  startSerial();
  const bool setup = wifi::start();
  inbox = xQueueCreate(16, sizeof(std::string *));
  // An empty message means "connected": a real one always has a command.
  web::start({.connected = [] { post(""); }, .message = [](std::string text) { if (!text.empty()) post(std::move(text)); }});
  xTaskCreatePinnedToCore(coreTask, "core", 8192, setup ? &inbox : nullptr, 5, nullptr, 1);
}
