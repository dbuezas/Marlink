// Reads the file out of a multipart/form-data body, the way slicers and browsers send it, while it arrives.
#pragma once
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace marlink {

// An upload goes on until nothing came for this long. After a gap in the WiFi, computers wait twice as long before each new
// try, so 3 s without WiFi can already be 6 s without data. Marlin itself gets a sign of life meanwhile.
inline constexpr uint32_t UPLOAD_PATIENCE_MS = 15000;

// Source: int(char *to, size_t size), returns the bytes read, 0 at the end, negative for an error.
template <class Source>
class Multipart {
  Source source_;
  const std::string end_;  // what comes after each part: CR LF -- boundary
  char buffer_[2048];
  size_t size_ = 0;
  bool inFile_ = false;

  bool fill() {
    if (size_ == sizeof buffer_) return true;
    const int got = source_(buffer_ + size_, sizeof buffer_ - size_);
    if (got <= 0) return false;
    size_ += got;
    return true;
  }
  void drop(size_t count) {
    memmove(buffer_, buffer_ + count, size_ - count);
    size_ -= count;
  }
  // Takes the text up to a mark, and the mark. For headers and short fields: they have to fit into the buffer.
  bool take(std::string_view mark, std::string &text) {
    for (;;) {
      const size_t at = std::string_view(buffer_, size_).find(mark);
      if (at != std::string_view::npos) {
        text.assign(buffer_, at);
        drop(at + mark.size());
        return true;
      }
      if (size_ == sizeof buffer_ || !fill()) return false;
    }
  }
  static std::string quoted(std::string_view headers, std::string_view key) {
    const size_t at = headers.find(key);
    if (at == headers.npos) return "";
    headers.remove_prefix(at + key.size());
    return std::string(headers.substr(0, headers.find('"')));
  }
  // What OctoPrint takes for a yes. Python programs send "True".
  static bool isTrue(std::string text) {
    for (char &c : text) c = char(tolower(uint8_t(c)));
    return text == "true" || text == "yes" || text == "y" || text == "1";
  }
  // Reads the fields up to the next file, whose name it returns. Empty: there is none.
  std::string readFields() {
    std::string text;
    while (take("\r\n\r\n", text)) {
      if (startsWithEnd(text)) break;
      const std::string file = quoted(text, "filename=\"");
      if (!file.empty()) return file;
      const std::string name = quoted(text, " name=\"");
      if (!take(end_, text)) break;
      if (name == "print") print = isTrue(text);
    }
    return "";
  }

 public:
  std::string filename;
  bool print = false;  // it can come before or after the file, so it is only sure once read() returned 0

  Multipart(Source source, std::string_view boundary) : source_(source), end_("\r\n--" + std::string(boundary)) {}

  // Reads the fields before the file. False: there is no file.
  bool findFile() {
    std::string text;
    if (!take(std::string_view(end_).substr(2), text)) return false;  // the first boundary has no CR LF before it
    filename = readFields();
    return inFile_ = !filename.empty();
  }

  // The file's data: the bytes read, 0 at its end, negative if the body stopped before that.
  int read(char *to, size_t size) {
    if (!inFile_) return 0;
    for (;;) {
      const std::string_view have(buffer_, size_);
      const size_t end = have.find(end_);
      if (end == 0) {
        inFile_ = false;
        drop(end_.size());
        readFields();
        while (size_ = 0, fill()) {}  // the rest of the body
        return 0;
      }
      // The last bytes may be the start of the boundary: only pass on what cannot be.
      const size_t sure = end != have.npos ? end : size_ >= end_.size() ? size_ - end_.size() + 1 : 0;
      if (sure) {
        const size_t count = std::min(sure, size);
        memcpy(to, buffer_, count);
        drop(count);
        return int(count);
      }
      if (!fill()) return -1;
    }
  }

 private:
  static bool startsWithEnd(std::string_view text) { return text.substr(0, 2) == "--"; }
};

}  // namespace marlink
