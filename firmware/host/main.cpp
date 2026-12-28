// The real core as a program for this computer, for `bun dev` and the tests. One frame per line, first a letter,
// then the data with newlines as \n and backslashes as double backslashes:
//   in:  S serial data, C client message, N client connected, T the clock in ms
//   out: S serial data, B broadcast, R next baud rate, W wifi settings
#include <iostream>

#include "../core/marlink.hpp"

static std::string escape(std::string_view text) {
  std::string out;
  for (const char c : text) out += c == '\n' ? "\\n" : c == '\\' ? "\\\\" : std::string(1, c);
  return out;
}

static std::string unescape(std::string_view text) {
  std::string out;
  for (size_t i = 0; i < text.size(); i++)
    if (text[i] == '\\' && i + 1 < text.size()) {
      i++;
      out += text[i] == 'n' ? '\n' : text[i];
    } else
      out += text[i];
  return out;
}

struct Host : marlink::Platform {
  static void frame(char type, std::string_view data) { std::cout << type << escape(data) << '\n' << std::flush; }
  void serialWrite(std::string_view data) override { frame('S', data); }
  void nextBaudRate() override { frame('R', ""); }
  void broadcast(const std::string &json) override { frame('B', json); }
  void setWifi(std::string_view name, std::string_view password) override {
    frame('W', std::string(name) + "\n" + std::string(password));
  }
};

int main(int argc, char **argv) {
  Host host;
  marlink::Marlink core(host, argc > 1 && std::string_view(argv[1]) == "--setup");
  std::string line;
  while (std::getline(std::cin, line)) {
    if (line.empty()) continue;
    const std::string data = unescape(std::string_view(line).substr(1));
    switch (line[0]) {
      case 'S': core.onSerial(data); break;
      case 'C': core.onClientMessage(data); break;
      case 'N': core.onClientConnected(); break;
      case 'T': core.tick(std::stoul(data)); break;
    }
  }
}
