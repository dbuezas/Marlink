#include "blackbox.hpp"

#include <algorithm>
#include <mutex>

#include "esp_attr.h"
#include "esp_system.h"
#include "esp_timer.h"

namespace blackbox {

// One of these is for the time before this start, the other one for now.
struct Record {
  static constexpr uint32_t VALID = 0x4D4C4242;
  uint32_t valid, written, seconds;  // all bytes ever written: the newest ones are in the ring
  char ring[2800];
};
RTC_NOINIT_ATTR static Record records[2];  // 8 KB is all there is of this memory
RTC_NOINIT_ATTR static uint32_t current;
static std::mutex lock;

static bool good(const Record &record) { return record.valid == Record::VALID; }

void start() {
  // Without power the memory is full of nonsense, which must not look like something.
  if (esp_reset_reason() == ESP_RST_POWERON || current > 1) {
    current = 0;
    records[0].valid = 0;
  }
  current ^= 1;
  records[current].written = records[current].seconds = 0;
  records[current].valid = Record::VALID;
}

static void put(std::string_view text) {
  auto &record = records[current];
  for (const char c : text) record.ring[record.written++ % sizeof record.ring] = c;
}

void add(std::string_view line) {
  const std::lock_guard guard(lock);
  auto &record = records[current];
  record.seconds = esp_timer_get_time() / 1000000;
  put(std::to_string(record.seconds));
  put(" ");
  put(line.substr(0, 200));
  put("\n");
}

static const char *reason() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "the power came back";
    case ESP_RST_SW: return "Marlink restarted itself";
    case ESP_RST_PANIC: return "a crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return "something hung";
    case ESP_RST_BROWNOUT: return "the voltage was too low";
    default: return "unknown";
  }
}

std::string before() {
  std::string text = std::string("Reason of the last restart: ") + reason() + "\n";
  const auto &record = records[current ^ 1];
  if (!good(record)) return text + "Nothing is known about the time before.\n";
  text += "Seconds since the start before that, and the last lines:\n";
  const size_t size = sizeof record.ring, have = std::min<size_t>(record.written, size);
  const size_t first = (record.written - have) % size, part = std::min(have, size - first);
  text.reserve(text.size() + have);
  const size_t lines = text.size();
  text.append(record.ring + first, part).append(record.ring, have - part);
  if (record.written > size) text.erase(lines, text.find('\n', lines) + 1 - lines);  // the rest of a line that is lost
  return text;
}

}  // namespace blackbox
