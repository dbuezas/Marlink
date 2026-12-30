// Reads the file out of a multipart/form-data body, the way slicers and browsers send it, while it arrives.
#pragma once
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <string_view>

namespace marlink {

// An upload goes on until nothing came for this long. After a gap in the WiFi, computers wait twice as long before each new
// try, so 3 s without WiFi can already be 6 s without data. Marlin itself gets a sign of life meanwhile.
inline constexpr uint32_t UPLOAD_PATIENCE_MS = 15000;

// Source: int(char *to, size_t size), returns the bytes read, 0 at the end, negative for an error.
// BUFFER: also the most that it reads at once.
template <class Source, size_t BUFFER = 2048>
class Multipart {
  Source source_;
  const std::string end_;  // what comes after each part: CR LF -- boundary
  // Looks only at every 40th byte or so: the file has to go through this at full speed.
  const std::boyer_moore_horspool_searcher<std::string::const_iterator> findEnd_{end_.begin(), end_.end()};
  char buffer_[BUFFER];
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
  // How many of these bytes surely belong to the file: up to the boundary, or to what may be the start of one.
  size_t sure(std::string_view data) const {
    const size_t end = std::search(data.begin(), data.end(), findEnd_) - data.begin();
    if (end < data.size()) return end;
    size_t at = data.size() - std::min(data.size(), end_.size() - 1);
    while ((at = data.find('\r', at)) != data.npos && data.substr(at) != std::string_view(end_).substr(0, data.size() - at)) at++;
    return std::min(at, data.size());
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
      if (have.substr(0, end_.size()) == end_) {
        inFile_ = false;
        drop(end_.size());
        readFields();
        while (size_ = 0, fill()) {}  // the rest of the body
        return 0;
      }
      if (const size_t count = std::min(sure(have), size)) {
        memcpy(to, buffer_, count);
        drop(count);
        return int(count);
      }
      // The buffer is empty, or has what may be the start of the boundary.
      const size_t most = std::min(size, sizeof buffer_);
      if (size_ >= most) {
        if (!fill()) return -1;
        continue;
      }
      // Straight to where the data goes: only what is not sure goes through the buffer.
      memcpy(to, buffer_, size_);
      const int got = source_(to + size_, most - size_);
      if (got <= 0) return -1;
      const std::string_view data(to, size_ + got);
      const size_t count = sure(data);
      size_ = data.size() - count;
      memcpy(buffer_, to + count, size_);
      if (count) return int(count);
    }
  }

 private:
  static bool startsWithEnd(std::string_view text) { return text.substr(0, 2) == "--"; }
};

}  // namespace marlink
