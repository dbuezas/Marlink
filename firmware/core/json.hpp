// Fixed-size value types for the protocol, and a small JSON writer for them.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>

namespace marlink {

// A string with a maximum length: longer text is cut, never at the middle of a UTF-8 character.
template <size_t N>
class Text {
  char data_[N + 1] = {};
  size_t size_ = 0;

 public:
  Text &operator=(std::string_view text) {
    size_ = text.size() < N ? text.size() : N;
    if (size_ < text.size())
      while (size_ && (uint8_t(text[size_]) & 0xC0) == 0x80) size_--;
    memcpy(data_, text.data(), size_);
    return *this;
  }
  operator std::string_view() const { return {data_, size_}; }
  bool empty() const { return !size_; }
  bool operator==(std::string_view text) const { return std::string_view(*this) == text; }
  bool operator!=(std::string_view text) const { return !(*this == text); }
};

template <class T, size_t N>
struct List {
  T items[N] = {};
  size_t size = 0;
  T *add() { return size < N ? &(items[size++] = T{}) : nullptr; }
  const T *begin() const { return items; }
  const T *end() const { return items + size; }
};

class Json {
  std::string out_;
  bool first_ = true;
  // The bytes of the UTF-8 character at the start of a text, 0 if there is none.
  static size_t sizeOfFirst(std::string_view text) {
    const auto byte = [text](size_t i) { return i < text.size() ? uint8_t(text[i]) : uint8_t(0); };
    const uint8_t first = byte(0), second = byte(1);
    const size_t size = first < 0x80 ? 1 : first < 0xC2 ? 0 : first < 0xE0 ? 2 : first < 0xF0 ? 3 : first < 0xF5 ? 4 : 0;
    for (size_t i = 1; i < size; i++)
      if ((byte(i) & 0xC0) != 0x80) return 0;
    // Numbers that have a shorter form, halves of a pair, and numbers after the last character.
    const bool wrong = (first == 0xE0 && second < 0xA0) || (first == 0xED && second > 0x9F) || (first == 0xF0 && second < 0x90) ||
                       (first == 0xF4 && second > 0x8F);
    return wrong ? 0 : size;
  }
  void separate() {
    if (!first_) out_ += ',';
    first_ = true;
  }

 public:
  void open(char bracket) {
    out_ += bracket;
    first_ = true;
  }
  void close(char bracket) {
    out_ += bracket;
    first_ = false;
  }
  void key(std::string_view name) {
    separate();
    value(name);
    out_ += ':';
  }
  // Browsers close the connection at bytes that are not UTF-8, and noise on the serial port has those: they become "?".
  void value(std::string_view text) {
    out_ += '"';
    for (size_t size; !text.empty(); text.remove_prefix(size)) {
      const char c = text[0];
      size = sizeOfFirst(text);
      if (!size) {
        out_ += '?';
        size = 1;
      } else if (c == '"' || c == '\\') {
        out_ += '\\';
        out_ += c;
      } else if (uint8_t(c) < 0x20) {
        char escaped[8];
        snprintf(escaped, sizeof escaped, "\\u%04x", c);
        out_ += escaped;
      } else
        out_ += text.substr(0, size);
    }
    out_ += '"';
    first_ = false;
  }
  void value(const char *text) { value(std::string_view(text)); }
  void value(bool flag) { raw(flag ? "true" : "false"); }
  void value(uint32_t number) { raw(std::to_string(number)); }
  void value(float number) {
    char text[24];
    snprintf(text, sizeof text, "%.1f", double(number));
    raw(text);
  }
  template <size_t N>
  void value(const Text<N> &text) {
    value(std::string_view(text));
  }
  template <class T, size_t N>
  void value(const List<T, N> &list) {
    array(list);
  }
  template <class T>
  auto value(const T &object) -> decltype(object.write(*this)) {
    object.write(*this);
    first_ = false;
  }
  template <class Items>
  void array(const Items &items) {
    open('[');
    for (const auto &one : items) item(one);
    close(']');
  }
  // One more in an array that is open.
  template <class T>
  void item(const T &one) {
    separate();
    value(one);
  }
  void raw(std::string_view text) {
    out_ += text;
    first_ = false;
  }
  std::string &str() { return out_; }
};

}  // namespace marlink
