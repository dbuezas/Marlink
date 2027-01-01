#include "card.hpp"

#include "../code_memory.hpp"

#include <Arduino.h>
#include <SPI.h>
#include <SdFat.h>
#include <common/FsUtf.h>
#include <common/upcase.h>

#include <algorithm>
#include <deque>

namespace card {
namespace {

constexpr int CS = 5;
constexpr uint32_t CLOCK_MHZ = 40;
constexpr uint32_t PRINTER_QUIET_MS = 15000;  // a slow print reads the next part of its file only every few seconds
constexpr char TEMPORARY[] = "MARLINK.TMP";
constexpr size_t SECTOR = 512;
constexpr uint32_t BUSY_MS = 1000;
constexpr size_t MAX_NAME = 128;

SdFat32 sd;
File32 file;
uint8_t (&rest)[SECTOR] = codeMemory.sector;  // what does not fill a sector yet

volatile uint32_t printerAt;
volatile bool printerSeen = false;
IRAM_ATTR void onSelect() {
  printerAt = millis();
  printerSeen = true;
}

// The library sends a sector in 1.6 times the time it takes on the wire. This is the same with nothing in between, straight
// to the SPI controller: it takes up to 64 bytes at once.
void transfer(uint32_t bits) {
  SPI1U1 = (SPI1U1 & ~((SPIMMOSI << SPILMOSI) | (SPIMMISO << SPILMISO))) | (bits - 1) << SPILMOSI | (bits - 1) << SPILMISO;
  SPI1CMD |= SPIBUSY;
}
uint32_t exchange(uint32_t data, uint32_t bits) {
  SPI1W0 = data;
  transfer(bits);
  while (SPI1CMD & SPIBUSY) {}
  return SPI1W0 & ((1u << bits) - 1);
}
bool send(const uint8_t *data) {
  constexpr uint32_t START = 0xFC, ACCEPTED = 0x05;
  exchange(START, 8);
  const uint32_t *from = reinterpret_cast<const uint32_t *>(data);
  for (size_t sent = 0; sent < SECTOR; sent += 64) {
    volatile uint32_t *to = &SPI1W0;
    for (int i = 0; i < 16; i++) *to++ = *from++;
    transfer(512);
    while (SPI1CMD & SPIBUSY) {}
  }
  return (exchange(0xFFFFFF, 24) >> 16 & 0x1F) == ACCEPTED;  // two bytes of checksum, which nobody checks, and the answer
}

// A sector of a read that goes on and on, started with readStart().
bool receive(uint8_t *data) {
  constexpr uint32_t WAIT = 0xFF, START = 0xFE;
  const uint32_t since = millis();
  for (uint32_t got; (got = exchange(0xFF, 8)) != START;)
    if (got != WAIT || millis() - since > BUSY_MS) return false;
  uint32_t *to = reinterpret_cast<uint32_t *>(data);
  for (size_t got = 0; got < SECTOR; got += 64) {
    volatile uint32_t *from = &SPI1W0;
    for (int i = 0; i < 16; i++) from[i] = ~0u;  // the card would take anything else for a command
    transfer(512);
    while (SPI1CMD & SPIBUSY) {}
    for (int i = 0; i < 16; i++) *to++ = from[i];
  }
  exchange(0xFFFF, 16);  // checksum
  return true;
}

void letGo() {
  SPI.end();
  for (const int pin : {CS, 12, 13, 14}) pinMode(pin, INPUT);
  attachInterrupt(digitalPinToInterrupt(CS), onSelect, FALLING);
}

// The folder somebody looked at last. A computer that has the card as a network drive asks for it again and again, and may
// not disturb the printer every time. Big uploads need the RAM: they forget it.
constexpr size_t MAX_KNOWN = 12000;
constexpr uint32_t SMALL_UPLOAD = 64 * 1024;
std::deque<char> known;  // of each entry: Fixed, the name, 0
std::string knownFolder;
uint16_t knownDate, knownTime;
bool isKnown = false;
struct Fixed {
  uint32_t size;
  uint16_t date, time;
  bool folder;
};

void remember(const Fixed &fixed, const char *name) {
  const char *from = reinterpret_cast<const char *>(&fixed);
  known.insert(known.end(), from, from + sizeof fixed);
  known.insert(known.end(), name, name + strlen(name) + 1);
}

// One file changed, so there is no need to read its folder again. No entry: it was deleted.
void update(const std::string &path, const Fixed *entry) {
  const size_t slash = path.find_last_of('/');
  if (!knows(slash == path.npos ? "" : path.substr(0, slash))) return;
  const std::string name = path.substr(slash + 1);
  for (auto at = known.begin(); at != known.end();) {
    const auto text = at + sizeof(Fixed), end = std::find(text, known.end(), '\0');
    if (!same(std::string(text, end), name)) {
      at = end + 1;
      continue;
    }
    if (entry)
      std::copy_n(reinterpret_cast<const char *>(entry), sizeof *entry, at);
    else
      known.erase(at, end + 1);
    return;
  }
  if (!entry) return;
  if (name.size() >= MAX_NAME || known.size() >= MAX_KNOWN) return forget();
  remember(*entry, name.c_str());
}

// Where a folder has the entry of a file, and what it says: the dates, the size, and where the data is.
struct Place {
  uint32_t sector = 0, index = 0;
  DirFat_t entry;
};

// The library knows the sector, but does not tell.
bool locate(const std::string &path, Place &place) {
  const size_t slash = path.find_last_of('/');
  File32 folder, item;
  if (!item.open(path.c_str(), O_RDONLY) || !item.dirEntry(&place.entry) ||
      !folder.open(slash == path.npos ? "/" : path.substr(0, slash).c_str(), O_RDONLY))
    return false;
  const uint32_t at = item.dirIndex() * sizeof(DirFat_t);
  if (!folder.seekSet(at + 1)) return false;
  place.index = item.dirIndex() % (SECTOR / sizeof(DirFat_t));
  place.sector = folder.isRootFixed() ? sd.rootDirStart() + at / SECTOR
                                      : sd.dataStartSector() + (folder.curCluster() - 2) * sd.sectorsPerCluster() +
                                            at / SECTOR % sd.sectorsPerCluster();
  return true;
}

// Writes another content into an entry. The name stays. This is one sector, so after a power cut it is all there or not at all.
bool change(const Place &place, const DirFat_t &to) {
  uint8_t *sector = sd.cacheClear();
  if (!sector || !sd.card()->readSector(place.sector, sector)) return false;
  DirFat_t &entry = reinterpret_cast<DirFat_t *>(sector)[place.index];
  if (memcmp(entry.name, place.entry.name, sizeof entry.name)) return false;
  memcpy(&entry.createTimeMs, &to.createTimeMs, sizeof entry - offsetof(DirFat_t, createTimeMs));
  return sd.card()->writeSector(place.sector, sector);
}

DirFat_t withoutData(DirFat_t entry) {
  memset(entry.firstClusterHigh, 0, sizeof entry.firstClusterHigh);
  memset(entry.firstClusterLow, 0, sizeof entry.firstClusterLow);
  memset(entry.fileSize, 0, sizeof entry.fileSize);
  return entry;
}

// The entry lets go of the data before that is free: else, after a power cut, it would lead to the data of the next file.
bool erase(const std::string &path) {
  Place place;
  File32 item;
  return item.open(path.c_str(), O_RDWR) && locate(path, place) && change(place, withoutData(place.entry)) && item.remove();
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

std::string allowed(std::string name) {
  for (char &c : name)
    if (uint8_t(c) < 0x20 || c == 0x7F || strchr("|<>^+=?/[];:,*\"\\", c)) c = '_';
  return name;
}

bool same(const std::string &a, const std::string &b) {
  if (a == b) return true;
  const char *one = a.c_str(), *other = b.c_str();
  const auto next = [](const char *&from) {
    uint32_t c = 0;
    from = FsUtf::mbToCp(from, from + 4, &c);
    return c > 0xFFFF ? c : toUpcase(c);
  };
  while (*one && *other)
    if (next(one) != next(other) || !one || !other) return false;
  return !*one && !*other;
}

void forget() {
  std::deque<char>().swap(known);
  isKnown = false;
}

bool knows(const std::string &folder, Entry *self) {
  if (!isKnown || !same(folder, knownFolder)) return false;
  if (self) self->date = knownDate, self->time = knownTime;
  return true;
}

std::string list(const std::string &folder, const std::function<void(const Entry &)> &each) {
  char name[MAX_NAME];
  Fixed fixed;
  if (knows(folder)) {
    for (auto at = known.begin(); at != known.end();) {
      std::copy_n(at, sizeof fixed, reinterpret_cast<char *>(&fixed));
      at += sizeof fixed;
      char *to = name;
      while ((*to++ = *at++)) {}
      each({name, fixed.size, fixed.date, fixed.time, fixed.folder});
    }
    return "";
  }
  forget();
  const Session session;
  if (!session.error().empty()) return session.error();
  File32 parent, item;
  if (!parent.open(folder.empty() ? "/" : folder.c_str()) || !parent.isDir()) return "There is no such folder";
  isKnown = true;
  knownFolder = folder;
  knownDate = knownTime = 0;
  parent.getModifyDateTime(&knownDate, &knownTime);
  for (; item.openNext(&parent, O_RDONLY); item.close(), yield()) {
    if (item.isHidden() || !item.getName(name, sizeof name) || name[0] == '.' || !strcmp(name, TEMPORARY)) continue;
    fixed = {};
    fixed.size = item.isDir() ? 0 : item.fileSize();
    fixed.folder = item.isDir();
    item.getModifyDateTime(&fixed.date, &fixed.time);
    if (isKnown && known.size() < MAX_KNOWN)
      remember(fixed, name);
    else
      forget();  // too many
    each({name, fixed.size, fixed.date, fixed.time, fixed.folder});
  }
  return "";
}

std::string read(const std::string &path, char *buffer, size_t size,
                 const std::function<bool(const uint8_t *data, size_t size, uint32_t total)> &each) {
  const Session session;
  if (!session.error().empty()) return session.error();
  File32 source;
  if (path.empty() || !source.open(path.c_str(), O_RDONLY) || source.isDir()) return "There is no such file";
  // Most files are in one piece on the card: then one long read takes less time.
  uint32_t first, last, left = source.fileSize();
  if (left && source.contiguousRange(&first, &last) && sd.card()->readStart(first)) {
    bool good = true;
    while (left && good) {
      const size_t count = std::min<size_t>(left, size);
      for (size_t at = 0; at < count && good; at += SECTOR) good = receive(reinterpret_cast<uint8_t *>(buffer) + at);
      if (!good || !each(reinterpret_cast<uint8_t *>(buffer), count, source.fileSize())) break;
      left -= count;
    }
    sd.card()->readStop();
    return good ? "" : "Reading from the SD card failed";
  }
  for (int got; (got = source.read(buffer, size)) > 0;)
    if (!each(reinterpret_cast<uint8_t *>(buffer), got, source.fileSize())) break;
  return "";
}

std::string remove(const std::string &path) {
  const Session session;
  if (!session.error().empty()) return session.error();
  File32 item;
  if (path.empty() || !item.open(path.c_str(), O_RDONLY)) return "There is no such file";
  if (item.isDir()) {
    forget();
    return item.rmRfStar() ? "" : "The folder could not be deleted";
  }
  item.close();
  if (!erase(path)) return "The file could not be deleted";
  update(path, nullptr);
  return "";
}

std::string makeFolder(const std::string &path) {
  const Session session;
  if (!session.error().empty()) return session.error();
  forget();
  return sd.mkdir(path.c_str(), false) ? "" : "The folder could not be made";
}

std::string rename(const std::string &from, const std::string &to) {
  const Session session;
  if (!session.error().empty()) return session.error();
  forget();
  constexpr char FAILED[] = "The file could not be renamed";
  File32 source, target;
  if (from.empty() || to.empty() || !source.open(from.c_str(), O_RDONLY)) return "There is no such file";
  if (from == to) return "";
  // A folder cannot go into itself: nobody would find it again. The library does not look.
  for (size_t slash = to.find('/'); source.isDir() && slash != to.npos; slash = to.find('/', slash + 1)) {
    File32 parent;
    if (parent.open(to.substr(0, slash).c_str(), O_RDONLY) && parent.firstSector() == source.firstSector()) return FAILED;
  }
  if (!target.open(to.c_str(), O_RDONLY)) return sd.rename(from.c_str(), to.c_str()) ? "" : FAILED;
  if (!same(from, to)) {
    // A power cut during a rename can leave two names for the same data: then removing one takes the data of both.
    if (source.firstSector() && source.firstSector() == target.firstSector()) return FAILED;
    return erase(to) && sd.rename(from.c_str(), to.c_str()) ? "" : FAILED;  // only files: never a folder
  }
  // The same file in other letters, which FAT takes for the same name: it needs a name in between. One that everybody sees,
  // because after a power cut the file still has it.
  std::string between = from;
  do between.insert(between.find_last_of('/') + 1, "~");
  while (sd.exists(between.c_str()));
  return sd.rename(from.c_str(), between.c_str()) && sd.rename(between.c_str(), to.c_str()) ? "" : FAILED;
}

bool Writer::fail(const char *reason) {
  if (error_.empty()) error_ = reason;
  return false;
}

// With the step and the card's own error code, because a person can do little about it but report it.
bool Writer::broken(const char *step) {
  return fail(("Writing to the SD card failed (" + std::string(step) + ", " + std::to_string(sd.sdErrorCode()) + ")").c_str());
}

bool Writer::open(const std::string &name, uint32_t expected) {
  file = {};  // after an error it can still be open
  // An empty file takes the name first. Without room for it in the folder (512 entries on FAT16, a long name takes
  // several), this fails before anything is sent. The same for what cannot be replaced, such as a folder.
  placeholder_ = !sd.exists(name.c_str());
  if (!file.open(name.c_str(), O_WRONLY | O_CREAT) || !file.close()) {
    placeholder_ = false;
    return fail("The folder of the SD card is full, or the card does not take this file name");
  }
  name_ = name;
  if (expected > SMALL_UPLOAD) forget();
  erase(TEMPORARY);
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
    while (exchange(0xFF, 8) != 0xFF) {
      if (millis() - since > BUSY_MS) return broken("busy");
      yield();
    }
    return send(data) || broken("write");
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
  // The two files swap their data. The new data has no entry for a moment, but never two: then deleting one of them would
  // also take the data of the other. So the name always has all of the old data or all of the new.
  Place mine, other;
  if (!file.close() || !locate(TEMPORARY, mine) || !locate(name_, other)) return broken("name");
  if (!change(mine, withoutData(mine.entry)) || !change(other, mine.entry)) return broken("swap");
  placeholder_ = false;
  change(mine, other.entry);  // the destructor deletes it
  const Fixed fixed = {written_, getLe16(mine.entry.modifyDate), getLe16(mine.entry.modifyTime), false};
  update(name_, &fixed);
  return true;
}

Writer::~Writer() {
  if (streaming_) sd.card()->writeStop();
  if (open_) {
    file.close();
    erase(TEMPORARY);
  }
  if (placeholder_) {
    forget();
    erase(name_);
  }
}

}  // namespace card
