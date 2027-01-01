#include "printer.hpp"

#include <algorithm>
#include <functional>
#include <memory>
#include <utility>

#include "../core/marlink.hpp"
#include "blackbox.hpp"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "driver/uart.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "pins.hpp"
#include "web.hpp"
#include "wifi.hpp"

namespace printer {

using marlink::Block;

static constexpr auto UART = uart_port_t(board::pins.uart);
static constexpr size_t BLOCKS = marlink::BinaryUpload::WINDOW + 2;  // one more fills up from the network, one is spare

// Work for the core's task. It sleeps until something is here or on the serial port.
using Work = std::function<void(marlink::Marlink &)>;
static QueueHandle_t inbox, serialEvents;
static void post(Work work) {
  auto *item = new Work(std::move(work));
  xQueueSend(inbox, &item, portMAX_DELAY);
}

// The running upload, for the task that brings the data.
static Block *blocks;
static QueueHandle_t freeBlocks;
static EventGroupHandle_t uploadEvents;
constexpr EventBits_t READY = 1, ENDED = 2;
static size_t uploadBlockSize;
static std::string uploadError;

// Marlin with BINARY_FILE_TRANSFER_SPI takes packets as an SPI slave, which is much faster than serial. It still
// answers over serial.
class Spi {
  spi_device_handle_t device_ = nullptr;
  spi_transaction_t transactions_[4] = {};
  size_t next_ = 0;
  marlink::Queue<const uint8_t *> sending_;

  void waitForOne() {
    spi_transaction_t *done;
    spi_device_get_trans_result(device_, &done, portMAX_DELAY);
    sending_.pop_front();
  }

 public:
  void start() {
    constexpr auto &pins = board::pins;
    if (pins.spiReady < 0) return;
    gpio_config_t ready = {};
    ready.pin_bit_mask = 1ULL << std::max(pins.spiReady, 0);
    ready.mode = GPIO_MODE_INPUT;
    ready.pull_down_en = GPIO_PULLDOWN_ENABLE;
    ESP_ERROR_CHECK(gpio_config(&ready));
    spi_bus_config_t bus = {};
    bus.mosi_io_num = pins.spiData;
    bus.miso_io_num = -1;
    bus.sclk_io_num = pins.spiClock;
    bus.quadwp_io_num = bus.quadhd_io_num = -1;
    bus.max_transfer_sz = sizeof(Block::packet);
    ESP_ERROR_CHECK(spi_bus_initialize(SPI3_HOST, &bus, SPI_DMA_CH_AUTO));
    spi_device_interface_config_t device = {};
    device.clock_speed_hz = 80'000'000;
    device.spics_io_num = pins.spiSelect;
    device.queue_size = std::size(transactions_);
    ESP_ERROR_CHECK(spi_bus_add_device(SPI3_HOST, &device, &device_));
  }
  bool offered() const { return device_ && gpio_get_level(gpio_num_t(board::pins.spiReady)); }
  void send(const uint8_t *packet, size_t size) {
    if (sending_.size() == std::size(transactions_)) waitForOne();
    auto &transaction = transactions_[next_];
    next_ = (next_ + 1) % std::size(transactions_);
    transaction = {};
    transaction.length = size * 8;
    transaction.tx_buffer = packet;
    ESP_ERROR_CHECK(spi_device_queue_trans(device_, &transaction, portMAX_DELAY));
    sending_.push_back(packet);
  }
  // Returns when the packet is not needed any more.
  void waitFor(const uint8_t *packet) {
    while (std::find(sending_.begin(), sending_.end(), packet) != sending_.end()) waitForOne();
  }
};

struct Board : marlink::Platform {
  Spi spi;
  bool useSpi = false;  // for the running upload

  // Sleeps while the driver's buffer is full. uart_write_bytes() alone does not: it keeps the CPU busy until there is
  // space, and an upload that takes more than 5 seconds would end in a restart by the watchdog.
  static void write(const char *data, size_t size) {
    while (size) {
      size_t space = 0;
      uart_get_tx_buffer_free_size(UART, &space);
      if (space < std::min<size_t>(size, 256)) {
        vTaskDelay(1);
        continue;
      }
      const size_t part = std::min(size, space);
      uart_write_bytes(UART, data, part);
      data += part;
      size -= part;
    }
  }
  void serialWrite(std::string_view data) override { write(data.data(), data.size()); }
  void setBaudRate(uint32_t rate) override {
    uart_wait_tx_done(UART, pdMS_TO_TICKS(100));
    uart_set_baudrate(UART, rate);
    uart_flush_input(UART);
  }
  marlink::BaudSettings loadBaudSettings() override {
    marlink::BaudSettings settings;
    nvs_handle_t storage;
    if (nvs_open("marlink", NVS_READONLY, &storage) != ESP_OK) return settings;  // nothing saved yet
    nvs_get_u32(storage, "baud", &settings.fixed);
    nvs_get_u32(storage, "last_baud", &settings.last);
    nvs_close(storage);
    return settings;
  }
  void saveBaudSettings(const marlink::BaudSettings &settings) override {
    nvs_handle_t storage;
    if (nvs_open("marlink", NVS_READWRITE, &storage) != ESP_OK) return;
    nvs_set_u32(storage, "baud", settings.fixed);
    nvs_set_u32(storage, "last_baud", settings.last);
    nvs_commit(storage);
    nvs_close(storage);
  }
  void broadcast(const std::string &json) override {
    constexpr std::string_view LOG = R"({"log":")", END = R"("})";
    if (std::string_view(json).substr(0, LOG.size()) == LOG)
      blackbox::add(std::string_view(json).substr(LOG.size(), json.size() - LOG.size() - END.size()));
    web::broadcast(json);
  }
  std::string deviceId() override { return wifi::deviceId(); }
  void setWifi(std::string_view name, std::string_view password) override { wifi::configure(name, password); }

  void sendPacket(const uint8_t *packet, size_t size) override {
    if (useSpi) {
      spi.waitFor(packet);  // sent before, now with new contents
      spi.send(packet, size);
    } else
      write(reinterpret_cast<const char *>(packet), size);
  }
  bool leaveSpi() override { return std::exchange(useSpi, false); }
  void release(Block *block) override {
    spi.waitFor(block->packet);
    block->size = 0;
    xQueueSend(freeBlocks, &block, 0);
  }
  void uploadReady(size_t blockSize) override {
    uploadBlockSize = blockSize;
    xEventGroupSetBits(uploadEvents, READY);
  }
  void uploadEnded(std::string_view error) override {
    uploadError = error;
    useSpi = false;
    xEventGroupSetBits(uploadEvents, ENDED);
  }
};
static Board platform;

static void startSerial() {
  uart_config_t config = {};
  config.baud_rate = marlink::BAUD_RATES[0];  // the core sets the right one
  config.data_bits = UART_DATA_8_BITS;
  config.parity = UART_PARITY_DISABLE;
  config.stop_bits = UART_STOP_BITS_1;
  config.source_clk = UART_SCLK_DEFAULT;
  // At 1 Mbaud and more, long answers lost bytes with a smaller buffer or with the default FIFO threshold (120).
  ESP_ERROR_CHECK(uart_driver_install(UART, 8192, 4096, 32, &serialEvents, 0));
  ESP_ERROR_CHECK(uart_param_config(UART, &config));
  ESP_ERROR_CHECK(uart_set_pin(UART, board::pins.tx, board::pins.rx, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
  ESP_ERROR_CHECK(uart_set_rx_full_threshold(UART, 64));
  // Marlin's "ok" to a packet is shorter than that: it arrives when the line is silent for 2 bytes, not for the usual 10.
  ESP_ERROR_CHECK(uart_set_rx_timeout(UART, 2));
}

static void readSerial(marlink::Marlink &core) {
  static char data[1024];
  for (;;) {
    size_t waiting = 0;
    uart_get_buffered_data_len(UART, &waiting);
    if (!waiting) return;
    const int size = uart_read_bytes(UART, data, std::min(waiting, sizeof data), 0);
    if (size <= 0) return;
    core.onSerial({data, size_t(size)});
  }
}

// Only this task touches the core.
static void coreTask(void *setup) {
  static marlink::Marlink core(platform, setup != nullptr);
  const QueueSetHandle_t either = xQueueCreateSet(32 + 16);
  // Only an empty queue can be added, and Marlin may be talking already. readSerial() needs no event for that.
  while (xQueueAddToSet(serialEvents, either) != pdPASS) xQueueReset(serialEvents);
  xQueueAddToSet(inbox, either);
  for (;;) {
    const auto source = xQueueSelectFromSet(either, pdMS_TO_TICKS(10));
    if (source == inbox) {
      Work *item;
      if (xQueueReceive(inbox, &item, 0) == pdTRUE) {
        const std::unique_ptr<Work> work(item);
        (*work)(core);
      }
    } else if (source == serialEvents) {
      uart_event_t event;
      xQueueReceive(serialEvents, &event, 0);
    }
    readSerial(core);
    core.tick(uint32_t(esp_timer_get_time() / 1000));
  }
}

void start(bool setup) {
  freeBlocks = xQueueCreate(BLOCKS, sizeof(Block *));
  blocks = static_cast<Block *>(heap_caps_calloc(BLOCKS, sizeof(Block), MALLOC_CAP_DMA));
  uploadEvents = xEventGroupCreate();
  inbox = xQueueCreate(16, sizeof(Work *));
  ESP_ERROR_CHECK(blocks && inbox && uploadEvents && freeBlocks ? ESP_OK : ESP_ERR_NO_MEM);
  for (size_t i = 0; i < BLOCKS; i++) {
    auto *block = &blocks[i];
    xQueueSend(freeBlocks, &block, 0);
  }
  platform.spi.start();
  startSerial();
  // The stacks here and in the other files: about twice what /device says that they use at most.
  xTaskCreatePinnedToCore(coreTask, "core", 5120, setup ? &inbox : nullptr, 6, nullptr, 1);
}

void clientConnected() {
  post([](auto &core) { core.onClientConnected(); });
}
void clientMessage(std::string message) {
  post([message = std::move(message)](auto &core) { core.onClientMessage(message); });
}

marlink::Response octoprint(const char *method, std::string_view path, const std::string &body) {
  static const SemaphoreHandle_t done = xSemaphoreCreateBinary();  // only the web server's task comes here
  marlink::Response response;
  post([&](auto &core) {
    response = marlink::octoprint(core, method, path, body);
    xSemaphoreGive(done);
  });
  xSemaphoreTake(done, portMAX_DELAY);
  return response;
}

size_t startUpload(const std::string &name, uint32_t size, marlink::Packing packing) {
  xEventGroupClearBits(uploadEvents, READY | ENDED);
  post([=](auto &core) {
    platform.useSpi = platform.spi.offered();
    core.startUpload(name, size, packing);
  });
  const auto bits = xEventGroupWaitBits(uploadEvents, READY | ENDED, pdFALSE, pdFALSE, portMAX_DELAY);
  return bits & ENDED ? 0 : uploadBlockSize;
}

Block *freeBlock() {
  Block *block;
  while (!(xEventGroupGetBits(uploadEvents) & ENDED))
    if (xQueueReceive(freeBlocks, &block, pdMS_TO_TICKS(100)) == pdTRUE) return block;
  return nullptr;
}

void add(Block *block) {
  post([block](auto &core) { core.upload().add(block); });
}
void finishUpload(bool print) {
  post([print](auto &core) { core.finishUpload(print); });
}
void cancelUpload(const char *reason) {
  post([reason](auto &core) { core.cancelUpload(reason); });
}

std::string uploadResult() {
  xEventGroupWaitBits(uploadEvents, ENDED, pdFALSE, pdFALSE, portMAX_DELAY);
  return uploadError;
}

}  // namespace printer
