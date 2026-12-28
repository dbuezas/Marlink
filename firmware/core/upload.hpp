// Writes a file to the printer's SD card with Marlin's binary file transfer (Marlin: feature/binary_stream.h).
// Never waits: the owner passes in Marlin's lines, file data and the time.
#pragma once
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>

namespace marlink {

// File data with room for the packet around it, so it goes from the network to the printer without being copied.
struct Block {
  static constexpr size_t HEADER = 8, MAX_DATA = 4096, TRAILER = 2, PADDING = 4;
  size_t size = 0;
  alignas(4) uint8_t packet[HEADER + MAX_DATA + TRAILER + PADDING];
  uint8_t *data() { return packet + HEADER; }
};

class Upload {
 public:
  // Unacknowledged packets on the way: Marlin takes in the next ones while it writes to the card.
  static constexpr size_t WINDOW = 3;

  class Port {
   public:
    virtual ~Port() = default;
    virtual void serialWrite(std::string_view data) = 0;
    // A packet for Marlin, by the fastest way there is. It must stay unchanged until it is on the wire.
    virtual void sendPacket(const uint8_t *packet, size_t size) = 0;
    // The upload does not need this block any more.
    virtual void release(Block *block) = 0;
    // Marlin is ready for file data, in blocks of up to this size.
    virtual void uploadReady(size_t blockSize) = 0;
    // Finished. The error is empty when the file is complete on the card.
    virtual void uploadEnded(std::string_view error) = 0;
  };

  explicit Upload(Port &port) : port_(port) {}

  void start(std::string_view name, uint32_t now);
  void add(Block *block);  // the upload owns it until release()
  void finish() { finished_ = true; }
  void cancel(std::string_view reason);

  bool active() const { return phase_ != Phase::idle; }
  uint32_t acknowledged() const { return acknowledged_; }

  void onLine(std::string_view line);
  void tick(uint32_t now);

 private:
  // The order of a good upload, then the clean-up after a failure, which ends with leave too.
  enum class Phase : uint8_t { idle, enter, sync, query, open, data, close, drain, resync, abort, leave };
  struct Sent {
    Block *block;  // nullptr: a query that only keeps the transfer alive
    uint8_t sync;
  };

  void enter(Phase phase);
  void next();
  void fail(std::string_view reason);
  void sendControl();
  void sendData(const Sent &sent);
  void fillWindow();
  void acknowledge(size_t count);
  void resendWindow();
  void onDataLine(std::string_view line);
  void releaseAll();
  bool cleaningUp() const { return phase_ >= Phase::drain; }

  Port &port_;
  Phase phase_ = Phase::idle;
  std::string name_, error_, reason_;  // reason_: Marlin's last "echo:", which explains a failure
  uint32_t now_ = 0, since_ = 0;       // since_: the last progress in this phase
  uint8_t sync_ = 0, tries_ = 0;
  size_t blockSize_ = 0;
  bool acked_ = false, answered_ = false, opened_ = false, finished_ = false;
  std::deque<Block *> waiting_;
  std::deque<Sent> window_;
  uint32_t acknowledged_ = 0;
  alignas(4) uint8_t control_[96];
};

// The name to use on the card: long names only when Marlin can write them.
std::string cardName(std::string_view name, bool longNames);

}  // namespace marlink
