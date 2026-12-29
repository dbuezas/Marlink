// The files on the SD card, packed: of each its path, a 0, its name, a 0 and its size. Strings of their own would take
// twice as much RAM.
#pragma once
#include <algorithm>
#include <deque>
#include <string>
#include <string_view>

#include "generated/protocol.hpp"

namespace marlink {

class FileList {
  // Not in one piece, which may be hard to find in the RAM.
  std::deque<char> bytes_;
  size_t count_ = 0;

  void add(std::string_view text) {
    bytes_.insert(bytes_.end(), text.begin(), text.end());
    bytes_.push_back('\0');
  }

 public:
  size_t size() const { return count_; }
  void clear() {
    std::deque<char>().swap(bytes_);
    count_ = 0;
  }
  // The texts have no 0 inside: they come from lines of text.
  void add(const File &file) {
    add(std::string_view(file.path));
    add(std::string_view(file.name));
    for (int shift = 0; shift < 32; shift += 8) bytes_.push_back(char(file.size >> shift));
    count_++;
  }

  // From the first to the last. The list must not change meanwhile.
  class Reader {
    std::deque<char>::const_iterator at_, end_;
    std::string text() {
      const auto end = std::find(at_, end_, '\0');
      std::string text(at_, end);
      at_ = end + 1;
      return text;
    }

   public:
    explicit Reader(const FileList &list) : at_(list.bytes_.begin()), end_(list.bytes_.end()) {}
    bool next(File &file) {
      if (at_ == end_) return false;
      file.path = text();
      file.name = text();
      file.size = 0;
      for (int shift = 0; shift < 32; shift += 8) file.size |= uint32_t(uint8_t(*at_++)) << shift;
      return true;
    }
  };
};

}  // namespace marlink
