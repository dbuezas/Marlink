// Messages on their way to the dashboards, while the network is slower than the printer talks.
#pragma once
#include <algorithm>
#include <deque>
#include <string>
#include <string_view>

namespace marlink {

// Only the newest state and the newest list of files are of use, so older ones make room at once, and those two always
// arrive. The lines of the terminal get what is left of the limit: when it is full, the oldest are lost.
class Outbox {
  static constexpr size_t OVERHEAD = 48;  // of the RAM for a message, beside its text
  const size_t limit_;
  std::deque<std::string> messages_;
  size_t size_ = 0;

  static bool startsWith(std::string_view text, std::string_view start) { return text.substr(0, start.size()) == start; }
  static size_t sizeOf(const std::string &text) { return text.size() + OVERHEAD; }
  std::deque<std::string>::iterator erase(std::deque<std::string>::iterator message) {
    size_ -= sizeOf(*message);
    return messages_.erase(message);
  }
  void eraseAll(std::string_view start) {
    for (auto message = messages_.begin(); message != messages_.end();)
      message = startsWith(*message, start) ? erase(message) : message + 1;
  }

 public:
  explicit Outbox(size_t limit) : limit_(limit) {}

  void add(const std::string &text) {
    // How each kind of message starts, see protocol.ts.
    constexpr std::string_view STATE = R"({"state":)", FILES = R"({"from":)", FIRST_FILES = R"({"from":0,)", LOG = R"({"log":)";
    if (startsWith(text, STATE)) eraseAll(STATE);
    if (startsWith(text, FIRST_FILES)) eraseAll(FILES);
    messages_.push_back(text);
    size_ += sizeOf(text);
    while (size_ > limit_) {
      const auto oldest = std::find_if(messages_.begin(), messages_.end(), [&](const auto &m) { return startsWith(m, LOG); });
      if (oldest == messages_.end()) break;
      erase(oldest);
    }
  }
  bool empty() const { return messages_.empty(); }
  std::string next() {
    std::string text = std::move(messages_.front());
    size_ -= sizeOf(text);
    messages_.pop_front();
    return text;
  }
};

}  // namespace marlink
