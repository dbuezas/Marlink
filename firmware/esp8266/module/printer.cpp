#include "printer.hpp"

#include <Arduino.h>
#include <EEPROM.h>

#include <algorithm>
#include <memory>
#include <vector>

#include "../../core/marlink.hpp"
#include "../code_memory.hpp"
#include "../device.hpp"

namespace printer {

using marlink::Block;

namespace {

// Of the serial port. Marlin's longest answers, such as a list of files, arrive while a web page is on its way out.
constexpr size_t RECEIVE = 2048;
// Two on their way to Marlin, and one that fills up from the network.
constexpr size_t BLOCKS = 3;

// The upload that is running. The blocks take 4 KB each, so they exist only for that long. One more is in the memory for code,
// which nothing else uses here meanwhile.
std::vector<std::unique_ptr<Block>> blocks;
static_assert(sizeof(Block) <= sizeof(CodeMemory));
Block &codeBlock = *reinterpret_cast<Block *>(&codeMemory);
std::vector<Block *> freeBlocks;
bool active = false, ended = false;
size_t blockSize = 0;  // 0: Marlin is not ready for data
std::string uploadError;

// Messages for the dashboards. They go out together: the network library takes the RAM of a whole packet, 1.6 KB, for every
// write, however short it is.
std::string outbox;
void sendOutbox() {
  if (outbox.empty()) return;
  for (auto &client : device::dashboards)
    if (client.connected()) device::send(client, outbox);
  outbox.clear();
}

struct Settings {
  static constexpr uint32_t MARK = 0x4D4C4B31;
  uint32_t mark = 0;
  marlink::BaudSettings baud;
};

struct Board : marlink::Platform {
  // Returns when everything is in the serial port's own buffer of 128 bytes. The network goes on meanwhile.
  static void write(const char *data, size_t size) {
    while (size) {
      const size_t part = std::min<size_t>(size, Serial.availableForWrite());
      if (!part) {
        yield();
        continue;
      }
      Serial.write(data, part);
      data += part;
      size -= part;
    }
  }
  void serialWrite(std::string_view data) override { write(data.data(), data.size()); }
  void sendPacket(const uint8_t *packet, size_t size) override { write(reinterpret_cast<const char *>(packet), size); }
  bool leaveSpi() override { return false; }
  void setBaudRate(uint32_t rate) override {
    Serial.flush();
    Serial.updateBaudRate(rate);
    while (Serial.read() >= 0) {}
  }

  marlink::BaudSettings loadBaudSettings() override {
    Settings settings;
    EEPROM.begin(sizeof settings);
    EEPROM.get(0, settings);
    EEPROM.end();
    return settings.mark == Settings::MARK ? settings.baud : marlink::BaudSettings{};
  }
  void saveBaudSettings(const marlink::BaudSettings &baud) override {
    Settings settings;
    settings.mark = Settings::MARK;
    settings.baud = baud;
    EEPROM.begin(sizeof settings);
    EEPROM.put(0, settings);
    EEPROM.end();
  }

  void broadcast(const std::string &json) override {
    if (std::none_of(device::dashboards, device::dashboards + device::MAX_DASHBOARDS, [](WiFiClient &c) { return c.connected(); }))
      return;
    if (outbox.size() + json.size() > TCP_MSS) sendOutbox();
    if (json.size() < TCP_MSS) return device::addFrame(outbox, json);
    // Too long for the outbox: it goes out as it is, without a second copy in the RAM.
    const std::string head = device::frameHead(json.size());
    for (auto &client : device::dashboards) {
      if (client.connected()) device::send(client, head);
      if (client.connected()) device::send(client, json);
    }
  }
  std::string deviceId() override { return device::id(); }
  void setWifi(std::string_view name, std::string_view password) override { device::join(name, password); }

  void release(Block *block) override {
    block->size = 0;
    freeBlocks.push_back(block);
  }
  void uploadReady(size_t size) override { blockSize = size; }
  void uploadEnded(std::string_view error) override {
    uploadError = error;
    ended = true;
  }
} board;

marlink::Marlink *core;

}  // namespace

void start(bool setup) {
  Serial.setRxBufferSize(RECEIVE);
  Serial.begin(marlink::BAUD_RATES[0]);  // the core sets the right one
  core = new marlink::Marlink(board, setup);
}

void run() {
  char data[128];
  for (size_t waiting; (waiting = Serial.available());) core->onSerial({data, size_t(Serial.read(data, std::min(waiting, sizeof data)))});
  core->tick(millis());
  sendOutbox();
}

void clientConnected() { core->onClientConnected(); }
void clientMessage(std::string_view message) { core->onClientMessage(message); }
marlink::Response octoprint(std::string_view method, std::string_view path, std::string_view body) {
  return marlink::octoprint(*core, method, path, body);
}

bool uploading() { return active; }

std::string upload(const std::string &name, uint32_t size, const bool &print, const std::function<int(char *to, size_t size)> &read,
                   void (*wait)()) {
  // The first bytes say whether the file is packed, which Marlin has to know before it gets any data.
  char start[marlink::Packing::HEADER];
  size_t have = 0;
  while (have < sizeof start) {
    const int got = read(start + have, sizeof start - have);
    if (got < 0) return "The connection was lost";
    if (!got) break;
    have += got;
  }
  struct Running {
    Running() {
      active = true;
      ended = false;
      blockSize = 0;
    }
    ~Running() {
      active = false;
      if (freeBlocks.size() < blocks.size() + 1) return;  // the core still has one: they stay for the next upload
      freeBlocks.clear();
      blocks.clear();
    }
  } const running;
  if (blocks.empty()) freeBlocks.push_back(&codeBlock);
  while (blocks.size() < BLOCKS - 1) {
    blocks.emplace_back(new (std::nothrow) Block);
    if (!blocks.back()) {
      blocks.pop_back();
      return "Out of memory";
    }
    freeBlocks.push_back(blocks.back().get());
  }

  const auto packing = marlink::Packing::of({start, have});
  core->startUpload(name, size, packing);
  while (!blockSize && !ended) wait();

  size_t extra = have - packing.skip();  // read, but part of the file
  for (bool more = true; more && !ended;) {
    if (freeBlocks.empty()) {
      wait();
      continue;
    }
    Block *block = freeBlocks.back();
    freeBlocks.pop_back();
    memcpy(block->data(), start, extra);
    block->size = std::exchange(extra, 0);
    while (more && !ended && block->size < blockSize) {
      const int got = read(reinterpret_cast<char *>(block->data()) + block->size, blockSize - block->size);
      if (got < 0) core->cancelUpload("The connection was lost");
      more = got > 0;
      block->size += std::max(got, 0);
    }
    if (ended)
      board.release(block);
    else
      core->upload().add(block);
  }
  if (!ended) core->finishUpload(print);
  while (!ended) wait();
  return uploadError;
}

}  // namespace printer
