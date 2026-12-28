#pragma once
// Says over mDNS that this board has no IPv6 address. The Arduino library leaves that question without an answer, and
// macOS then waits 5 seconds each time somebody opens marlink-sd.local. RFC 6762, section 6.1: an NSEC record says it.
#include <lwip/ip.h>
#include <lwip/udp.h>

namespace noIpv6 {

inline constexpr uint16_t PORT = 5353;
inline udp_recv_fn library = nullptr;
inline std::string name;  // as in a DNS packet: each part after its length, then a zero

inline uint16_t number(const pbuf *packet, size_t at) { return pbuf_get_at(packet, at) << 8 | pbuf_get_at(packet, at + 1); }

// Whether our name is at this place, which moves to what follows it. Later names can point back to an earlier one.
inline bool isOurs(const pbuf *packet, size_t &at) {
  bool same = true, jumped = false;
  size_t read = at, compared = 0;
  for (int parts = 0; parts < 16 && read < packet->tot_len; parts++) {
    const uint8_t length = pbuf_get_at(packet, read);
    if (length >= 0xC0) {
      if (!jumped) at = read + 2;
      jumped = true;
      read = number(packet, read) & 0x3FFF;
      continue;
    }
    for (size_t i = 0; i <= length; i++, compared++) {
      const uint8_t c = pbuf_get_at(packet, read + i);
      same = same && compared < name.size() && (i ? tolower(c) : c) == uint8_t(name[compared]);
    }
    read += length + 1;
    if (length) continue;
    if (!jumped) at = read;
    return same && compared == name.size();
  }
  at = packet->tot_len;
  return false;
}

inline bool isAsked(const pbuf *packet) {
  if (packet->tot_len < 12 || pbuf_get_at(packet, 2) & 0x80) return false;  // that one is an answer
  size_t at = 12;
  for (int left = number(packet, 4); left > 0 && at < packet->tot_len; left--) {
    const bool ours = isOurs(packet, at);
    if (ours && number(packet, at) == 28) return true;  // AAAA
    at += 4;
  }
  return false;
}

inline void answer(udp_pcb *pcb) {
  using namespace std::string_literals;
  const std::string data = name + "\0\1\x40"s;  // of all the types of records, there is only A
  const std::string text = "\0\0\x84\0\0\0\0\1\0\0\0\0"s + name + "\0\x2F\x80\1\0\0\0\x78\0"s + char(data.size()) + data;
  pbuf *packet = pbuf_alloc(PBUF_TRANSPORT, text.size(), PBUF_RAM);
  if (!packet) return;
  pbuf_take(packet, text.data(), text.size());
  ip_addr_t everybody;
  IP_ADDR4(&everybody, 224, 0, 0, 251);
  udp_sendto_if(pcb, packet, &everybody, PORT, ip_current_input_netif());
  pbuf_free(packet);
}

inline void onPacket(void *arg, udp_pcb *pcb, pbuf *packet, const ip_addr_t *from, uint16_t port) {
  if (packet && port == PORT && isAsked(packet)) answer(pcb);
  library(arg, pcb, packet, from, port);
}

// Listens before the library does. It starts over with every change of the network, so this is called again and again.
inline void update(const char *host) {
  if (name.empty()) name = char(strlen(host)) + std::string(host) + "\5local" + '\0';
  for (udp_pcb *pcb = udp_pcbs; pcb; pcb = pcb->next) {
    if (pcb->local_port != PORT || pcb->recv == onPacket) continue;
    library = pcb->recv;
    pcb->recv = onPacket;
  }
}

}  // namespace noIpv6
