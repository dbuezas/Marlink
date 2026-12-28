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

// Calls back with the short name, the long name and the size of each G-code file. Needs a Session.
void list(const std::function<void(const char *path, const char *name, uint32_t size)> &each);

// A file's data, a buffer full at a time, until each() returns false. False: there is no such file. Needs a Session.
bool read(const std::string &name, char *buffer, size_t size,
          const std::function<bool(const uint8_t *data, size_t size, uint32_t total)> &each);

// Needs a Session.
bool remove(const std::string &name);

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
