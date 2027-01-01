// The SD card, which this board shares with the printer: both are wired to the same pins, and only one may use them.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace card {

void begin();

// The printer used the card a moment ago.
bool printerActive();

// Everybody who uses the card holds one of these, and only while needed. Afterwards the pins are free for the printer.
class Session {
  std::string error_;

 public:
  Session();
  ~Session();
  Session(const Session &) = delete;
  Session &operator=(const Session &) = delete;
  // Empty: the card is mine.
  const std::string &error() const { return error_; }
};

// The rest takes care of the Session itself. A returned text says what went wrong, empty: nothing.
// Paths start without a slash. "" is the main folder.

inline bool inMainFolder(const std::string &path) { return path.find('/') == path.npos; }

// The name without the characters that FAT does not take.
std::string allowed(std::string name);

// Whether FAT takes both for the same name: upper and lower case do not matter, also of letters such as ü.
bool same(const std::string &a, const std::string &b);

struct Entry {
  const char *name;
  uint32_t size;
  uint16_t date, time;  // as FAT stores them
  bool folder;
};
// What is in a folder, without hidden files. From memory, if it is the folder of the last time.
std::string list(const std::string &folder, const std::function<void(const Entry &)> &each);
// True if that is this folder. Then also its date.
bool knows(const std::string &folder, Entry *self = nullptr);
void forget();

// A file's data, a buffer full at a time, until each() returns false.
std::string read(const std::string &path, char *buffer, size_t size,
                 const std::function<bool(const uint8_t *data, size_t size, uint32_t total)> &each);
// A file, or a folder with everything in it.
std::string remove(const std::string &path);
std::string makeFolder(const std::string &path);
// Also to another folder. Replaces a file, but not a folder.
std::string rename(const std::string &from, const std::string &to);

// One new file. An older one with the same name stays until the new one is complete. Needs a Session.
class Writer {
  bool open_ = false, streaming_ = false, placeholder_ = false;
  uint32_t written_ = 0, reserved_ = 0, sectors_ = 0;
  std::string name_, error_;
  bool fail(const char *reason);
  bool broken(const char *step);
  bool sector(const uint8_t *data);

 public:
  ~Writer();
  // Up to the expected size, writing is several times faster.
  bool open(const std::string &name, uint32_t expected);
  bool write(const uint8_t *data, size_t size);
  bool finish();
  const std::string &error() const { return error_; }
};

}  // namespace card
