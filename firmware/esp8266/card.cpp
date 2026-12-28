#include "card.hpp"

#include <Arduino.h>
#include <SPI.h>
#include <SdFat.h>

#include <algorithm>

namespace card {
namespace {

constexpr int CS = 5;
constexpr uint32_t CLOCK_MHZ = 40;
constexpr uint32_t PRINTER_QUIET_MS = 15000;  // a slow print reads the next part of its file only every few seconds
constexpr char TEMPORARY[] = "MARLINK.TMP";
constexpr size_t SECTOR = 512;
constexpr uint32_t BUSY_MS = 1000;

SdFat32 sd;
File32 file;
alignas(4) uint8_t rest[SECTOR];  // what does not fill a sector yet

volatile uint32_t printerAt;
volatile bool printerSeen = false;
IRAM_ATTR void onSelect() {
  printerAt = millis();
  printerSeen = true;
}

void letGo() {
  SPI.end();
  for (const int pin : {CS, 12, 13, 14}) pinMode(pin, INPUT);
  attachInterrupt(digitalPinToInterrupt(CS), onSelect, FALLING);
}

bool isGcode(const char *name) {
  const char *dot = strrchr(name, '.');
  return dot && name[0] != '.' && (dot[1] == 'g' || dot[1] == 'G');
}

}  // namespace

void begin() { letGo(); }

bool printerActive() { return printerSeen && millis() - printerAt < PRINTER_QUIET_MS; }

Session::Session() {
  if (printerActive()) {
    error_ = "The printer is using the SD card";
    return;
  }
  detachInterrupt(digitalPinToInterrupt(CS));
  // Right after power-up, a card can need several tries.
  for (int tries = 0; tries < 8; tries++) {
    if (sd.begin(SdSpiConfig(CS, DEDICATED_SPI, SD_SCK_MHZ(CLOCK_MHZ)))) return;
    delay(50);
  }
  error_ = "The SD card does not answer";
  letGo();
}

Session::~Session() {
  if (!error_.empty()) return;
  sd.card()->syncDevice();
  letGo();
}

void list(const std::function<void(const char *, const char *, uint32_t)> &each) {
  File32 folder, item;
  if (!folder.open("/")) return;
  char name[128], path[13];
  while (item.openNext(&folder, O_RDONLY)) {
    if (!item.isDir() && !item.isHidden() && item.getName(name, sizeof name) && item.getSFN(path, sizeof path) && isGcode(name))
      each(path, name, item.fileSize());
    item.close();
    yield();
  }
}

bool read(const std::string &name, char *buffer, size_t size,
          const std::function<bool(const uint8_t *data, size_t size, uint32_t total)> &each) {
  File32 source;
  if (!source.open(name.c_str(), O_RDONLY) || source.isDir()) return false;
  for (int got; (got = source.read(buffer, size)) > 0;)
    if (!each(reinterpret_cast<uint8_t *>(buffer), got, source.fileSize())) break;
  return true;
}

bool remove(const std::string &name) { return sd.remove(name.c_str()); }

bool Writer::fail(const char *reason) {
  if (error_.empty()) error_ = reason;
  return false;
}

// With the step and the card's own error code, because a person can do little about it but report it.
bool Writer::broken(const char *step) {
  return fail(("Writing to the SD card failed (" + std::string(step) + ", " + std::to_string(sd.sdErrorCode()) + ")").c_str());
}

bool Writer::open(const std::string &name, uint32_t expected) {
  // An empty file takes the name first. Without room for it in the folder (512 entries on FAT16, a long name takes
  // several), this fails before anything is sent. And finish() cannot fail after it removed the older file.
  if (!sd.exists(name.c_str())) {
    if (!file.open(name.c_str(), O_WRONLY | O_CREAT | O_EXCL) || !file.close())
      return fail("The folder of the SD card is full, or the card does not take this file name");
    placeholder_ = true;
  }
  name_ = name;
  sd.remove(TEMPORARY);
  if (!file.open(TEMPORARY, O_RDWR | O_CREAT | O_TRUNC)) return fail("The SD card cannot be written");
  open_ = true;
  // One piece of the card in a row: then the data goes there in one long write, which is several times faster.
  uint32_t first, last;
  expected = (expected + SECTOR - 1) / SECTOR * SECTOR;
  if (expected && file.preAllocate(expected) && file.contiguousRange(&first, &last)) {
    reserved_ = expected;
    if (!sd.card()->writeStart(first)) return fail("The SD card cannot be written");
    streaming_ = true;
  }
  return true;
}

bool Writer::sector(const uint8_t *data) {
  // Bigger than expected: go on without the reserved piece, which is slower.
  if (streaming_ && sectors_ * SECTOR + SECTOR > reserved_) {
    streaming_ = false;
    if (!sd.card()->writeStop() || !file.truncate(sectors_ * SECTOR)) return broken("more");
  }
  sectors_++;
  if (streaming_) {
    // The network only works while this waits, and a card is busy for up to 35 ms at times.
    const uint32_t since = millis();
    do yield();
    while (sd.card()->isBusy() && millis() - since < BUSY_MS);
    return sd.card()->writeData(data) || broken("write");
  }
  return file.write(data, SECTOR) == SECTOR || fail("The SD card is full");
}

bool Writer::write(const uint8_t *data, size_t size) {
  if (!error_.empty()) return false;
  while (size) {
    const size_t have = written_ % SECTOR;
    if (!have && size >= SECTOR) {
      if (!sector(data)) return false;
      written_ += SECTOR, data += SECTOR, size -= SECTOR;
      continue;
    }
    const size_t count = std::min(size, SECTOR - have);
    memcpy(rest + have, data, count);
    written_ += count, data += count, size -= count;
    if (written_ % SECTOR == 0 && !sector(rest)) return false;
  }
  return true;
}

bool Writer::finish() {
  if (!error_.empty()) return false;
  if (const size_t have = written_ % SECTOR) {
    memset(rest + have, 0, SECTOR - have);
    if (!sector(rest)) return false;
  }
  if (streaming_) {
    streaming_ = false;
    if (!sd.card()->writeStop()) return broken("stop");
  }
  if (!file.truncate(written_) || !file.sync()) return broken("size");
  if (!sd.remove(name_.c_str()) || !file.rename(name_.c_str())) return broken("name");
  open_ = placeholder_ = false;
  return file.close() || broken("close");
}

Writer::~Writer() {
  if (streaming_) sd.card()->writeStop();
  if (open_) file.remove();
  if (placeholder_) sd.remove(name_.c_str());
}

}  // namespace card
