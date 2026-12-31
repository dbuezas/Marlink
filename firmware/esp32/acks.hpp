#pragma once

#include <cstddef>

// Faster receiving, for as long as this exists. One at a time.
//
// lwIP acknowledges every second packet, before the data is read. So the acknowledgement says that there is less room,
// and the sender waits for the next one, which has to wait for its turn on the air. More than half of them are of no use,
// and take air time from the data. Here, one acknowledges up to 16 packets, and gives their room back right away.
class FastReceive {
 public:
  explicit FastReceive(int socket);
  ~FastReceive();
  FastReceive(const FastReceive &) = delete;
  FastReceive &operator=(const FastReceive &) = delete;
  void read(size_t size);  // so many bytes were taken from the socket
};
