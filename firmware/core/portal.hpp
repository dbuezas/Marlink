// The first start, without a WiFi network to join: what the page shows, and what makes phones open it by themselves.
#pragma once
#include <algorithm>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "generated/protocol.hpp"

namespace marlink {

// The WiFi networks in reach, the strongest first.
class Networks {
  std::vector<Network> found_;

 public:
  // rssi: in dBm. A network with several access points comes several times.
  void add(std::string_view name, int rssi, bool secure) {
    if (name.empty()) return;  // a hidden one
    const uint32_t signal = uint32_t(std::clamp(2 * (rssi + 100), 0, 100));
    for (auto &network : found_)
      if (std::string_view(network.name) == name) {
        network.signal = std::max(network.signal, signal);
        return;
      }
    Network network;
    network.name = name;
    network.signal = signal;
    network.secure = secure;
    found_.push_back(network);
  }
  std::string json(std::string_view device) {
    std::sort(found_.begin(), found_.end(), [](const Network &a, const Network &b) { return a.signal > b.signal; });
    Json json;
    json.open('{');
    json.key("device");
    json.value(device);
    json.key("networks");
    json.array(found_);
    json.close('}');
    return json.str();
  }
};

// Turns a DNS question into its answer, in place: every name is this address. So a phone that checks for internet gets here,
// and shows the page. Returns the answer's size, or 0 if there is nothing to say.
inline size_t answerDns(uint8_t *packet, size_t size, size_t room, const uint8_t (&address)[4]) {
  constexpr size_t HEADER = 12;
  if (size < HEADER || packet[2] & 0x80 || packet[4] || packet[5] != 1) return 0;  // not one question
  size_t end = HEADER;
  while (end < size && packet[end]) end += packet[end] + 1;
  end += 5;  // the zero, type and class
  if (end > size) return 0;
  const bool ipv4 = !packet[end - 4] && packet[end - 3] == 1;
  const uint8_t record[] = {0xC0, HEADER, 0, 1, 0, 1, 0, 0, 0, 0, 0, 4, address[0], address[1], address[2], address[3]};
  if (end + sizeof record > room) return 0;
  packet[2] = 0x84, packet[3] = 0;  // an answer, from who knows
  memset(packet + 6, 0, 6);
  if (!ipv4) return end;  // there is no such address
  packet[7] = 1;
  memcpy(packet + end, record, sizeof record);
  return end + sizeof record;
}

}  // namespace marlink
