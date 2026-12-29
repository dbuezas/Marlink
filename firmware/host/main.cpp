// The real core as a program for this computer, for `bun dev` and the tests. One frame per line, first a letter,
// then the data with newlines as \n and backslashes as double backslashes:
//   in:  S serial data, C client message, N client connected, T the clock in ms
//        U start an upload (name, size, 1 to print it, first bytes in hex), D a block of it in hex, E its end, X cancel it
//        M parse a multipart body: boundary, size of the pieces it arrives in, body in hex
//        H a request of OctoPrint's API: method, path, body
//        A a DNS question in hex, L networks: name, dBm, 1 if secure, and so on
//        G messages for the outbox, one per line, after its limit in bytes
//   out: S serial data, B broadcast, R baud rate, W wifi settings, K baud settings to keep: fixed, last
//        P a packet in hex, Q the same by SPI, F a block is free again, Y ready for blocks of this size, O the upload ended (error)
//        H the response: status, body
//        A the DNS answer in hex, L the networks for the page
//        G what is left in the outbox
//        M the file found: name, print, size of the last read, contents in hex
#include <iostream>
#include <utility>

#include "../core/marlink.hpp"
#include "../core/multipart.hpp"
#include "../core/octoprint.hpp"
#include "../core/outbox.hpp"
#include "../core/portal.hpp"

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

static std::string toHex(const uint8_t *data, size_t size) {
  std::string out;
  char hex[3];
  for (size_t i = 0; i < size; i++) {
    snprintf(hex, sizeof hex, "%02x", data[i]);
    out += hex;
  }
  return out;
}

static marlink::Block *toBlock(const std::string &hex) {
  auto *block = new marlink::Block;
  for (size_t i = 0; i + 1 < hex.size() && block->size < marlink::Block::MAX_DATA; i += 2)
    block->data()[block->size++] = uint8_t(std::stoi(hex.substr(i, 2), nullptr, 16));
  return block;
}

static std::string fromHex(const std::string &hex) {
  std::string out;
  for (size_t i = 0; i + 1 < hex.size(); i += 2) out += char(std::stoi(hex.substr(i, 2), nullptr, 16));
  return out;
}

static std::string parseMultipart(const std::string &data) {
  const size_t boundary = data.find('\n'), piece = data.find('\n', boundary + 1);
  const size_t pieceSize = std::stoul(data.substr(boundary + 1));
  const std::string body = fromHex(data.substr(piece + 1));
  size_t at = 0;
  const auto source = [&](char *to, size_t size) {
    const size_t count = std::min({size, pieceSize, body.size() - at});
    memcpy(to, body.data() + at, count);
    at += count;
    return int(count);
  };
  marlink::Multipart form(source, data.substr(0, boundary));
  if (!form.findFile()) return "no file";
  std::string contents;
  char chunk[1000];
  int size;
  while ((size = form.read(chunk, sizeof chunk)) > 0) contents.append(chunk, size);
  return form.filename + "\n" + (form.print ? "1" : "0") + "\n" + std::to_string(size) + "\n" +
         toHex(reinterpret_cast<const uint8_t *>(contents.data()), contents.size());
}

static std::string throughOutbox(const std::string &data) {
  size_t at = data.find('\n');
  marlink::Outbox outbox(std::stoul(data));
  while (at != data.npos) {
    const size_t end = data.find('\n', at + 1);
    outbox.add(data.substr(at + 1, end == data.npos ? end : end - at - 1));
    at = end;
  }
  std::string left;
  while (!outbox.empty()) left += outbox.next() + "\n";
  return left;
}

struct Host : marlink::Platform {
  static void frame(char type, std::string_view data) { std::cout << type << escape(data) << '\n' << std::flush; }
  void serialWrite(std::string_view data) override { frame('S', data); }
  void sendPacket(const uint8_t *packet, size_t size) override {
    frame(spi ? 'Q' : 'P', toHex(packet, size));
  }
  bool spi = false;  // every upload starts with it
  bool leaveSpi() override { return std::exchange(spi, false); }
  void release(marlink::Block *block) override {
    delete block;
    frame('F', "");
  }
  void uploadReady(size_t blockSize) override { frame('Y', std::to_string(blockSize)); }
  void uploadEnded(std::string_view error) override {
    spi = false;
    frame('O', error);
  }
  std::string deviceId() override { return "host"; }
  void setBaudRate(uint32_t rate) override { frame('R', std::to_string(rate)); }
  marlink::BaudSettings baud;
  marlink::BaudSettings loadBaudSettings() override { return baud; }
  void saveBaudSettings(const marlink::BaudSettings &settings) override {
    frame('K', std::to_string(settings.fixed) + "\n" + std::to_string(settings.last));
  }
  void broadcast(const std::string &json) override { frame('B', json); }
  void setWifi(std::string_view name, std::string_view password) override {
    frame('W', std::string(name) + "\n" + std::string(password));
  }
};

int main(int argc, char **argv) {
  Host host;
  // Arguments: 1 without WiFi settings, and the baud settings kept from before
  if (argc > 3) host.baud = {uint32_t(std::stoul(argv[2])), uint32_t(std::stoul(argv[3]))};
  marlink::Marlink core(host, argc > 1 && argv[1][0] == '1');
  std::string line;
  while (std::getline(std::cin, line)) {
    if (line.empty()) continue;
    const std::string data = unescape(std::string_view(line).substr(1));
    switch (line[0]) {
      case 'S': core.onSerial(data); break;
      case 'C': core.onClientMessage(data); break;
      case 'N': core.onClientConnected(); break;
      case 'U': {
        host.spi = true;
        const size_t name = data.find('\n'), size = data.find('\n', name + 1);
        core.startUpload(data.substr(0, name), std::stoul(data.substr(name + 1)), data[size + 1] == '1',
                         marlink::Packing::of(fromHex(data.substr(size + 3))));
        break;
      }
      case 'H': {
        const size_t path = data.find('\n'), body = data.find('\n', path + 1);
        const auto response =
            marlink::octoprint(core, data.substr(0, path), data.substr(path + 1, body - path - 1), data.substr(body + 1));
        Host::frame('H', std::to_string(response.status) + "\n" + response.json);
        break;
      }
      case 'A': {
        std::string packet = fromHex(data);
        const size_t asked = packet.size();
        packet.resize(512);
        auto *bytes = reinterpret_cast<uint8_t *>(packet.data());
        Host::frame('A', toHex(bytes, marlink::answerDns(bytes, asked, packet.size(), {192, 168, 4, 1})));
        break;
      }
      case 'L': {
        marlink::Networks networks;
        for (size_t at = 0; at < data.size();) {
          const size_t rssi = data.find('\n', at) + 1, secure = data.find('\n', rssi) + 1;
          networks.add(data.substr(at, rssi - at - 1), std::stoi(data.substr(rssi)), data[secure] == '1');
          at = secure + 2;
        }
        Host::frame('L', networks.json("marlink"));
        break;
      }
      case 'G': Host::frame('G', throughOutbox(data)); break;
      case 'M': Host::frame('M', parseMultipart(data)); break;
      case 'D': core.upload().add(toBlock(data)); break;
      case 'E': core.upload().finish(); break;
      case 'X': core.cancelUpload(data); break;
      case 'T': core.tick(std::stoul(data)); break;
    }
  }
}
