#include "upload.hpp"

#include <cstdlib>
#include <cstring>

namespace marlink {
namespace {

// Packet: AD B5 | sync | protocol << 4 + type | size (2) | header checksum (2) | data | checksum of all (2).
// Marlin answers "ok<sync>", "rs<sync>" to get packets again from that one on, "ss<sync>,<max size>,<version>" to a SYNC,
// "fe" when it gives up. The file protocol also prints "PFT:" lines.
constexpr uint8_t SYNC = 0x01, CLOSE_STREAM = 0x02;
constexpr uint8_t QUERY = 0x10, OPEN = 0x11, CLOSE_FILE = 0x12, WRITE = 0x13, ABORT = 0x14;

constexpr uint32_t ENTER_MS = 100;     // Marlin says when it is in binary mode. If that line is lost, SYNC finds out
constexpr uint32_t ANSWER_MS = 3000;   // opening a file may take a while
constexpr uint32_t PACKET_MS = 1000;   // no "ok" for this long: send the window again
constexpr uint32_t QUIET_MS = 100;     // after a failure: no more answers to old packets are coming
constexpr uint32_t KEEP_ALIVE_MS = 4000;  // Marlin gives a transfer up after 10 s of silence
constexpr uint8_t MAX_TRIES = 10, CLEANUP_TRIES = 3;

bool startsWith(std::string_view text, std::string_view start) { return text.substr(0, start.size()) == start; }
bool isDigit(char c) { return c >= '0' && c <= '9'; }

// "ok12": 12. Plain "ok" belongs to G-code: -1.
int numberAfter(std::string_view line, std::string_view start) {
  if (!startsWith(line, start) || line.size() == start.size() || !isDigit(line[start.size()])) return -1;
  return atoi(std::string(line.substr(start.size(), 3)).c_str());
}

// Fletcher-16. Without a modulo per byte: 32 bits hold the sums of up to 5802 bytes.
struct Checksum {
  uint32_t low = 0, high = 0;
  void add(const uint8_t *data, size_t size) {
    static_assert(Block::HEADER + Block::MAX_DATA <= 5802, "the sums would overflow");
    const uint8_t *const end = data + size;
    while (data < end && uintptr_t(data) % 4) high += low += *data++;
    // Four bytes with one read: several times faster. Both chips are little endian. Not with memcpy(), which ESP-IDF's
    // compiler options turn into a call of the function, for every four bytes.
    using Word [[gnu::may_alias]] = uint32_t;
    for (; end - data >= 4; data += 4) {
      const uint32_t word = *reinterpret_cast<const Word *>(data);
      high += low += word & 0xFF;
      high += low += word >> 8 & 0xFF;
      high += low += word >> 16 & 0xFF;
      high += low += word >> 24;
    }
    while (data < end) high += low += *data++;
    low %= 255;
    high %= 255;
  }
  void write(uint8_t *to) const {
    to[0] = low;
    to[1] = high;
  }
};

// Puts header and checksums around the data at packet + HEADER. Returns the size to send.
size_t frame(uint8_t *packet, uint8_t type, uint8_t sync, size_t size) {
  packet[0] = 0xAD;
  packet[1] = 0xB5;
  packet[2] = sync;
  packet[3] = type;
  packet[4] = size & 0xFF;
  packet[5] = size >> 8;
  Checksum checksum;
  checksum.add(packet + 2, 4);
  checksum.write(packet + 6);
  size_t end = Block::HEADER;
  if (size) {
    checksum.add(packet + 6, 2 + size);
    end += size;
    checksum.write(packet + end);
    end += Block::TRAILER;
  }
  // Zeros up to a multiple of 4 bytes. Marlin skips them. At 80 MHz the ESP32's SPI sends a wrong byte otherwise.
  while (end % 4) packet[end++] = 0;
  return end;
}

}  // namespace

void BinaryUpload::start(std::string_view name, Packing packing, uint32_t now) {
  packing_ = packing;
  now_ = now;
  name_ = name.substr(0, 63);
  error_.clear();
  reason_.clear();
  sync_ = 0;
  blockSize_ = 0;
  acknowledged_ = 0;
  opened_ = finished_ = false;
  enter(Phase::enter);
}

void BinaryUpload::enter(Phase phase) {
  phase_ = phase;
  since_ = now_;
  tries_ = 0;
  acked_ = answered_ = false;
  switch (phase) {
    case Phase::idle:
      releaseAll();
      port_.uploadEnded(error_);
      break;
    case Phase::enter:
      port_.serialWrite("\nM28 B1\n");
      break;
    case Phase::data:
      port_.uploadReady(blockSize_);
      break;
    case Phase::drain:
      releaseAll();
      break;
    default:
      sendControl();
  }
}

void BinaryUpload::next() {
  switch (phase_) {
    case Phase::enter: return enter(Phase::sync);
    case Phase::sync: return enter(Phase::query);
    case Phase::query: return enter(Phase::open);
    case Phase::open:
      opened_ = true;
      return enter(Phase::data);
    case Phase::data: return enter(Phase::close);
    case Phase::close: return enter(Phase::leave);
    case Phase::drain: return enter(Phase::resync);
    case Phase::resync: return enter(opened_ ? Phase::abort : Phase::leave);
    case Phase::abort: return enter(Phase::leave);
    case Phase::leave:
      // If Marlin was not in binary mode after all, it read the packet as text: end that line.
      port_.serialWrite("\n");
      return enter(Phase::idle);
    case Phase::idle: return;
  }
}

void BinaryUpload::fail(std::string_view reason) {
  if (cleaningUp()) return next();
  error_ = reason;
  // No answer to SYNC: Marlin is not listening, more packets would be of no use.
  enter(phase_ <= Phase::sync ? Phase::leave : Phase::drain);
}

void BinaryUpload::cancel(std::string_view reason) {
  if (active() && !cleaningUp()) fail(reason);
}

void BinaryUpload::askWhetherBinary() {
  port_.sendPacket(control_, frame(control_, SYNC, 0, 0));
  port_.serialWrite("\n");  // a Marlin that reads it as text gets a complete line
}

bool BinaryUpload::leaveBinary(std::string_view answer) {
  const int sync = numberAfter(answer, "ss");
  if (sync < 0) return false;
  port_.sendPacket(control_, frame(control_, CLOSE_STREAM, sync, 0));
  return true;
}

void BinaryUpload::sendControl() {
  size_t size = 0;
  uint8_t type = 0;
  switch (phase_) {
    case Phase::sync:
    case Phase::resync: type = SYNC; break;
    case Phase::query: type = QUERY; break;
    case Phase::open:
      type = OPEN;
      control_[Block::HEADER] = 0;      // a real transfer, not a test
      control_[Block::HEADER + 1] = (packing_.compressor == 'H' ? 1 : 0) | (packing_.delta ? 2 : 0);
      memcpy(control_ + Block::HEADER + 2, name_.c_str(), name_.size() + 1);
      size = 2 + name_.size() + 1;
      break;
    case Phase::close: type = CLOSE_FILE; break;
    case Phase::abort: type = ABORT; break;
    case Phase::leave: type = CLOSE_STREAM; break;
    default: return;
  }
  tries_++;
  since_ = now_;
  port_.sendPacket(control_, frame(control_, type, sync_, size));
}

void BinaryUpload::sendData(const Sent &sent) {
  if (sent.block)
    port_.sendPacket(sent.block->packet, frame(sent.block->packet, WRITE, sent.sync, sent.block->size));
  else
    port_.sendPacket(control_, frame(control_, QUERY, sent.sync, 0));
}

void BinaryUpload::add(Block *block) {
  if (phase_ != Phase::data || !block->size) return port_.release(block);
  waiting_.push_back(block);
  fillWindow();
}

void BinaryUpload::fillWindow() {
  // A Marlin with small packets has a small receive buffer too: only one of them fits.
  const size_t limit = blockSize_ < 1024 ? 1 : WINDOW;
  while (window_.size() < limit && !waiting_.empty()) {
    if (window_.empty()) since_ = now_;
    window_.push_back({waiting_.front(), sync_++});
    waiting_.pop_front();
    sendData(window_.back());
  }
}

void BinaryUpload::acknowledge(size_t count) {
  while (count--) {
    if (auto *block = window_.front().block) {
      acknowledged_ += block->size;
      port_.release(block);
    }
    window_.pop_front();
  }
  tries_ = 0;
  since_ = now_;
  fillWindow();
}

void BinaryUpload::resendWindow() {
  if (++tries_ > MAX_TRIES) return fail("The printer keeps asking for the same data");
  since_ = now_;
  for (const auto &sent : window_) sendData(sent);
}

void BinaryUpload::onDataLine(std::string_view line) {
  if (const int number = numberAfter(line, "ok"); number >= 0) {
    for (size_t i = 0; i < window_.size(); i++)
      if (window_[i].sync == number) return acknowledge(i + 1);  // also covers the ones before it
  } else if (const int number = numberAfter(line, "rs"); number >= 0) {
    // Marlin has everything before that one, and dropped what came after.
    if (number == sync_) return acknowledge(window_.size());
    for (size_t i = 0; i < window_.size(); i++)
      if (window_[i].sync == number) {
        const uint8_t tries = i ? 0 : tries_;
        while (i--) {
          if (auto *block = window_.front().block) {
            acknowledged_ += block->size;
            port_.release(block);
          }
          window_.pop_front();
        }
        tries_ = tries;
        return resendWindow();
      }
  }
}

// The answer to QUERY: "PFT:version:0.1.0:compression:heatshrink,8,4". Marlin unpacks that one kind of heatshrink, and G-code
// delta from 0.2 on. Before 0.2, it would save anything else as it comes, and say that all went well.
bool BinaryUpload::canUnpack(std::string_view answer) const {
  constexpr std::string_view OLD = "PFT:version:0.1.", KIND = ":compression:";
  if (!packing_.compressor) return true;
  if (packing_.delta) return packing_.compressor == 'N' && !startsWith(answer, OLD);
  const size_t at = answer.find(KIND);
  return packing_.compressor == 'H' && at != answer.npos &&
         answer.substr(at + KIND.size()) ==
             "heatshrink," + std::to_string(packing_.window) + "," + std::to_string(packing_.lookahead);
}

void BinaryUpload::onLine(std::string_view line) {
  // Only these say why. Marlin prints others during every upload, such as "echo:Switching to Binary Protocol".
  constexpr std::string_view WHY = "echo:Binary transfer: ";
  if (startsWith(line, WHY)) reason_ = line.substr(WHY.size());
  if (phase_ == Phase::idle) return;
  // Marlin reads G-code again. It would execute the lines of a file that come now, so send nothing more.
  const bool restarted = line == "start";
  if (restarted || startsWith(line, "echo:Binary transfer: no ")) {  // "no packet for 10 s, back to G-code"
    if (!cleaningUp()) error_ = restarted ? "The printer restarted" : "The printer gave the transfer up";
    return enter(Phase::idle);
  }
  if (phase_ == Phase::drain) {
    since_ = now_;
    return;
  }
  if (phase_ == Phase::enter) {
    if (startsWith(line, "echo:Switching to Binary")) next();
    return;
  }
  if (startsWith(line, "fe")) return fail("The printer gave the transfer up");
  if (!cleaningUp()) {
    if (startsWith(line, "PFT:busy")) return fail("The printer is busy with its SD card");
    // Marlin ended the transfer by itself. After "PFT:ioerror" it may still have the file open, or saved a part of it.
    if (phase_ == Phase::close && startsWith(line, "PFT:invalid")) opened_ = false;
    if (startsWith(line, "PFT:fail") || startsWith(line, "PFT:ioerror") || startsWith(line, "PFT:invalid"))
      return fail(std::string("The printer cannot ") + (packing_.compressor ? "unpack or write" : "write") + " the file" +
                  (reason_.empty() ? "" : ": " + reason_));
  }
  if (phase_ == Phase::data) return onDataLine(line);

  if (startsWith(line, "ss")) {
    sync_ = numberAfter(line, "ss");
    const size_t comma = line.find(',');
    if (comma != line.npos) blockSize_ = atoi(std::string(line.substr(comma + 1)).c_str());
    if (blockSize_ > Block::MAX_DATA) blockSize_ = Block::MAX_DATA;
    acked_ = blockSize_ > 0 || cleaningUp();
  } else if (numberAfter(line, "ok") == sync_ && !acked_ && phase_ != Phase::sync && phase_ != Phase::resync) {
    acked_ = true;
    sync_++;
  } else if (const int number = numberAfter(line, "rs"); number >= 0) {
    sync_ = number;
    if (tries_ < CLEANUP_TRIES) sendControl();
  } else if (phase_ == Phase::query && startsWith(line, "PFT:version:")) {
    if (!canUnpack(line)) return fail("This Marlin cannot unpack this file. Upload it as plain G-code");
    answered_ = true;
  } else if (phase_ != Phase::query && startsWith(line, "PFT:success"))
    answered_ = true;

  const bool wantsAnswer = phase_ == Phase::query || phase_ == Phase::open || phase_ == Phase::close;
  if (acked_ && (answered_ || !wantsAnswer)) next();
}

void BinaryUpload::tick(uint32_t now) {
  now_ = now;
  const uint32_t waited = now_ - since_;
  switch (phase_) {
    case Phase::idle: return;
    case Phase::enter:
      if (waited >= ENTER_MS) next();
      return;
    case Phase::drain:
      if (waited >= QUIET_MS) next();
      return;
    case Phase::data:
      if (!window_.empty()) {
        if (waited >= PACKET_MS) resendWindow();
      } else if (finished_ && waiting_.empty())
        next();
      else if (waited >= KEEP_ALIVE_MS) {
        window_.push_back({nullptr, sync_++});
        since_ = now_;
        sendData(window_.back());
      }
      return;
    default:
      if (waited < ANSWER_MS) return;
      if (phase_ == Phase::sync && port_.leaveSpi()) tries_ = 0;
      // Once acknowledged, the same packet again would only confuse Marlin.
      if (acked_ || tries_ >= (cleaningUp() || phase_ == Phase::sync ? CLEANUP_TRIES : MAX_TRIES))
        fail("The printer does not answer. Is it busy with a long command?");
      else
        sendControl();
  }
}

void BinaryUpload::releaseAll() {
  for (const auto &sent : window_)
    if (sent.block) port_.release(sent.block);
  window_.clear();
  for (auto *block : waiting_) port_.release(block);
  waiting_.clear();
}

std::string cardName(std::string_view name, bool longNames) {
  if (const size_t slash = name.find_last_of("/\\"); slash != name.npos) name.remove_prefix(slash + 1);
  const size_t dot = name.rfind('.');
  const auto stem = name.substr(0, dot);
  const auto extension = dot == name.npos ? std::string_view("gcode") : name.substr(dot + 1);
  const auto clean = [longNames](std::string_view text, size_t limit) {
    std::string out;
    for (const char c : text) {
      const bool simple = isalnum(uint8_t(c)) || c == '_' || c == '-';
      // Characters that FAT or Marlin's command parser cannot take are replaced or left out.
      if (simple || (longNames && strchr(" .()&@", c)))
        out += c;
      else if (longNames)
        out += '_';
      if (out.size() == limit) break;
    }
    return out;
  };
  auto result = clean(stem, longNames ? 56 : 8);
  if (result.empty()) result = "upload";
  return result + "." + clean(extension, longNames ? 5 : 3);
}

}  // namespace marlink
