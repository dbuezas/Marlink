// One HTTP request at a time, straight from the TCP connection.
#pragma once
#include <ESP8266WiFi.h>
#include <lwip/priv/tcp_priv.h>

#include <algorithm>
#include <string>
#include <string_view>

inline constexpr uint32_t PATIENCE_MS = 5000;

// In packets. The library's 4 allow 0.5 MB/s, with the usual 10 ms of WiFi delay, and 20 more than twice that. A window
// takes RAM only while data waits, but then 1.6 KB per packet. Only uploads get 20: an update writes to the flash so slowly
// that data always waits.
inline constexpr uint32_t WINDOW = 8, WINDOW_UPLOAD = 20;
// Data that was asked for has to fit, whatever else takes RAM, such as open dashboards: without RAM the chip restarts.
inline constexpr uint32_t PACKET_RAM = 1650, SPARE_RAM = 7000;
inline uint32_t spare = SPARE_RAM;
inline uint32_t window = WINDOW * TCP_MSS;
inline tcp_pcb *connectionOf(WiFiClient &client) {
  for (tcp_pcb *pcb = tcp_active_pcbs; pcb; pcb = pcb->next)
    if (pcb->local_port == client.localPort() && pcb->remote_port == client.remotePort() &&
        ip_addr_get_ip4_u32(&pcb->remote_ip) == uint32_t(client.remoteIP()))
      return pcb;
  return nullptr;
}

inline void widen(WiFiClient &client, bool wide = true) {
  tcp_pcb *pcb = connectionOf(client);
  if (!pcb) return;
  // Closing with another window than the library's looks to it like data that nobody read: it would reset the connection.
  const uint32_t waiting = client.available();
  if (!wide) {
    pcb->rcv_wnd = TCP_WND;
    return;
  }
  const uint32_t announced = pcb->rcv_ann_right_edge - pcb->rcv_nxt;  // may still come, so it cannot be taken back
  const uint32_t room = (std::max(ESP.getFreeHeap(), spare) - spare) / PACKET_RAM * TCP_MSS;
  pcb->rcv_wnd = std::max(std::min(window - std::min(waiting, window), room), announced);
  // Not for every packet: each announcement takes time on the air, away from the data.
  const uint32_t more = pcb->rcv_wnd - announced;
  if (more >= window / 3 || (!waiting && announced < window / 2 && more >= 2 * TCP_MSS)) {
    pcb->rcv_ann_wnd = pcb->rcv_wnd;
    tcp_ack_now(pcb);
    tcp_output(pcb);
  }
}

// The other direction. The library sends 2 packets and waits, and counts at most 8. This has up to 12 on their way, as far as
// the RAM allows: reading 3.66 MB takes 4.1 s that way, and 5.2 s with 8. With 16 it is no faster (7 reads each).
class SendAhead {
  static constexpr uint32_t MOST = 12;
  WiFiClient &client_;

  static uint32_t onTheirWay(const tcp_pcb *pcb) {
    uint32_t count = 0;
    for (const tcp_seg *list : {pcb->unacked, pcb->unsent})
      for (; list; list = list->next) count++;
    return count;
  }

 public:
  explicit SendAhead(WiFiClient &client) : client_(client) {
    if (tcp_pcb *pcb = connectionOf(client)) pcb->snd_buf += MOST * TCP_MSS;
  }
  SendAhead(const SendAhead &) = delete;
  SendAhead &operator=(const SendAhead &) = delete;

  bool write(const uint8_t *data, size_t size) {
    for (uint32_t since = millis(); size;) {
      tcp_pcb *pcb = connectionOf(client_);
      if (!pcb || millis() - since > PATIENCE_MS) return false;
      const uint32_t count = onTheirWay(pcb);
      if (count >= MOST || (count >= 2 && ESP.getFreeHeap() < spare + PACKET_RAM)) {
        yield();
        continue;
      }
      pcb->snd_queuelen = std::min<uint32_t>(count, 4);  // the library's own count, which would stop it
      const size_t part = std::min<size_t>(size, TCP_MSS);
      if (client_.write(data, part) != part) return false;
      data += part, size -= part;
      since = millis();
    }
    return true;
  }

  // The library's numbers have to be right again before it goes on with the connection, or closes it.
  ~SendAhead() {
    for (const uint32_t since = millis(); millis() - since < PATIENCE_MS; delay(1)) {
      tcp_pcb *pcb = connectionOf(client_);
      if (!pcb) return;
      if (onTheirWay(pcb)) continue;
      pcb->snd_queuelen = 0;
      pcb->snd_buf = TCP_SND_BUF;
      return;
    }
    client_.abort();
  }
};

// %20 and the like.
inline std::string decode(std::string_view text) {
  std::string decoded;
  for (size_t at = 0; at < text.size(); at++)
    if (text[at] == '%' && at + 2 < text.size()) {
      decoded += char(strtol(std::string(text.substr(at + 1, 2)).c_str(), nullptr, 16));
      at += 2;
    } else
      decoded += text[at];
  return decoded;
}

// What to do while a request waits for data. Whoever talks to a printer cannot stop for that.
inline void (*meanwhile)() = [] { yield(); };

struct Request {
  WiFiClient client;
  std::string method, path, query, headers;
  uint32_t left = 0;     // bytes of the body still to come, or of this chunk of it
  bool chunked = false;  // the body comes in chunks, each with its size before it
  bool reusable = false;  // the client would send its next request over the same connection
  bool kept = false;      // and it was told that it can
  uint32_t patience = PATIENCE_MS;  // for the next data of the body

  // For an answer whose size the client knows. Returns the header that says whether the connection stays open.
  const char *connection() {
    kept = reusable && !left && !chunked;  // the rest of a body would look like the next request
    return kept ? "Connection: keep-alive\r\n" : "Connection: close\r\n";
  }

  std::string header(std::string_view name) const {
    for (size_t at = headers.find("\r\n"); at != headers.npos; at = headers.find("\r\n", at + 2)) {
      if (strncasecmp(headers.c_str() + at + 2, name.data(), name.size()) || headers[at + 2 + name.size()] != ':') continue;
      size_t from = at + 3 + name.size();
      while (headers[from] == ' ') from++;
      return headers.substr(from, headers.find("\r\n", from) - from);
    }
    return "";
  }

  std::string value(const std::string &key) const {
    size_t at = ("&" + query).find("&" + key + "=");
    if (at == query.npos) return "";
    at += key.size() + 1;
    std::string text = query.substr(at, query.find('&', at) - at);
    std::replace(text.begin(), text.end(), '+', ' ');
    return decode(text);
  }

  // Up to size bytes of the body. 0: its end, negative: the connection was lost.
  int read(char *to, size_t size) {
    if (!left && chunked && !nextChunk()) return -1;
    if (!left) return 0;
    if (!wait()) return -1;
    const int got = client.read(reinterpret_cast<uint8_t *>(to), std::min<size_t>(size, left));
    if (got > 0) left -= got;
    widen(client);
    return got;
  }

  // Closing while the rest of the body is on its way would make the client miss the answer.
  void drain(char *buffer, size_t size) {
    for (const uint32_t since = millis(); millis() - since < PATIENCE_MS && read(buffer, size) > 0;) {}
  }

  void answer(const char *status, const char *type, std::string_view body, const char *more = "") {
    std::string head = "HTTP/1.1 " + std::string(status) + "\r\nContent-Type: " + type + "\r\nContent-Length: " +
                       std::to_string(body.size()) + "\r\n" + connection() + more + "\r\n";
    client.write(head.data(), head.size());
    if (method == "HEAD") return;  // a body would look like the next answer
    std::string piece(std::min<size_t>(body.size(), 1024), '\0');  // not on the stack, which has only 4 KB
    for (size_t at = 0; at < body.size();) {  // from flash, in pieces that RAM can hold
      const size_t count = std::min(piece.size(), body.size() - at);
      memcpy_P(piece.data(), body.data() + at, count);
      if (client.write(piece.data(), count) != count) return;
      at += count;
    }
  }

 private:
  bool wait() {
    for (const uint32_t since = millis(); !client.available(); meanwhile()) {
      if (!client.connected() || millis() - since > patience) return false;
      widen(client);
    }
    return true;
  }
  bool line(std::string &text) {
    for (text.clear(); text.size() < 64;) {
      if (!wait()) return false;
      const char c = client.read();
      if (c == '\n') return true;
      if (c != '\r') text += c;
    }
    return false;
  }
  bool nextChunk() {
    std::string text;
    if (!line(text) || (text.empty() && !line(text))) return false;  // a line break ends the chunk before it
    left = strtoul(text.c_str(), nullptr, 16);
    if (!left) chunked = false;  // that was the last one
    return left || line(text);
  }
};

// Browsers let any web site send requests to any address, and say which site it was. Programs like curl do not.
inline bool foreign(const Request &request) {
  const std::string origin = request.header("Origin");
  return !origin.empty() && origin != "http://" + request.header("Host");
}
