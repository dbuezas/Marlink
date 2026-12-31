// Writes a file to the printer's SD card. Never waits: the owner passes in Marlin's lines, file data and the time.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>

#include "queue.hpp"

namespace marlink {

// File data with room for the packet around it, so it goes from the network to the printer without being copied.
struct Block {
  static constexpr size_t HEADER = 8, MAX_DATA = 4096, TRAILER = 2, PADDING = 4;
  size_t size = 0;
  alignas(4) uint8_t packet[HEADER + MAX_DATA + TRAILER + PADDING];
  uint8_t *data() { return packet + HEADER; }
};

// How a file from gcode-compress (https://github.com/dbuezas/gcode-compress) is packed. It starts with a header, which
// G-code never does: 0, "GC", the compressor (N none, H heatshrink, D deflate), its window and lookahead in bits, and
// 1 for G-code delta. Marlin unpacks the rest while it writes, or says what it needs to be built with.
struct Packing {
  static constexpr size_t HEADER = 7;
  char compressor = 0;  // 0: a plain file
  uint8_t window = 0, lookahead = 0;
  bool delta = false;

  static Packing of(std::string_view start) {
    if (start.size() < HEADER || start.substr(0, 3) != std::string_view("\0GC", 3)) return {};
    return {start[3], uint8_t(start[4]), uint8_t(start[5]), start[6] == 1};
  }
  // The part of the file that Marlin does not get.
  size_t skip() const { return compressor ? HEADER : 0; }
};

class Upload {
 public:
  class Port {
   public:
    virtual ~Port() = default;
    virtual void serialWrite(std::string_view data) = 0;
    // A packet for Marlin, by the fastest way there is. It must stay unchanged until it is on the wire.
    virtual void sendPacket(const uint8_t *packet, size_t size) = 0;
    // Marlin does not answer the first packet: send this upload over serial. False when it already goes that way.
    virtual bool leaveSpi() = 0;
    // The upload does not need this block any more.
    virtual void release(Block *block) = 0;
    // Marlin is ready for file data, in blocks of up to this size.
    virtual void uploadReady(size_t blockSize) = 0;
    // Finished. The error is empty when the file is complete on the card.
    virtual void uploadEnded(std::string_view error) = 0;
  };

  explicit Upload(Port &port) : port_(port) {}
  virtual ~Upload() = default;

  virtual void start(std::string_view name, Packing packing, uint32_t now) = 0;
  virtual void add(Block *block) = 0;  // the upload owns it until release()
  virtual void finish() = 0;           // that was the whole file
  virtual void cancel(std::string_view reason) = 0;

  virtual bool active() const = 0;
  virtual uint32_t acknowledged() const = 0;  // bytes of the file that Marlin has

  virtual void onLine(std::string_view line) = 0;
  virtual void tick(uint32_t now) = 0;

 protected:
  Port &port_;
};

// With Marlin's binary file transfer (Marlin: feature/binary_stream.h).
class BinaryUpload : public Upload {
 public:
  // Unacknowledged packets on the way: Marlin takes in the next ones while it writes to the card.
  static constexpr size_t WINDOW = 3;

  using Upload::Upload;
  void start(std::string_view name, Packing packing, uint32_t now) override;
  void add(Block *block) override;
  void finish() override { finished_ = true; }
  void cancel(std::string_view reason) override;
  bool active() const override { return phase_ != Phase::idle; }
  uint32_t acknowledged() const override { return acknowledged_; }

  // Marlin stays in binary mode, where it understands no G-code, when Marlink restarts during an upload.
  void askWhetherBinary();                     // only a Marlin in binary mode answers
  bool leaveBinary(std::string_view answer);  // true when this was that answer

  void onLine(std::string_view line) override;
  void tick(uint32_t now) override;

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
  bool canUnpack(std::string_view answer);
  bool cleaningUp() const { return phase_ >= Phase::drain; }

  Phase phase_ = Phase::idle;
  std::string name_, error_, reason_;  // reason_: Marlin's last "echo:", which explains a failure
  Packing packing_;
  uint32_t now_ = 0, since_ = 0;       // since_: the last progress in this phase
  uint8_t sync_ = 0, tries_ = 0;
  size_t blockSize_ = 0;
  bool acked_ = false, answered_ = false, finished_ = false;
  bool marlinChecks_ = false;  // Marlin refuses a packed file that it cannot unpack
  // Marlin said that it has the file open. Only then it may be told to abort: Marlin deletes the file it selected last,
  // and without an open transfer that is some other file of the user.
  bool opened_ = false;
  Queue<Block *> waiting_;
  Queue<Sent> window_;
  uint32_t acknowledged_ = 0;
  alignas(4) uint8_t control_[96];
};

// The name to use on the card: long names only when Marlin can write them.
std::string cardName(std::string_view name, bool longNames);

}  // namespace marlink
