#include "text_upload.hpp"

#include <cstdlib>

namespace marlink {
namespace {

constexpr uint32_t ANSWER_MS = 5000;  // Marlin says "busy" every 2 s, so this long without a word means lost bytes
constexpr uint32_t QUIET_MS = 50;     // no more answers to old lines are coming
constexpr uint8_t MAX_TRIES = 10, CLEANUP_TRIES = 3;
constexpr size_t MAX_LINE = 250;

bool startsWith(std::string_view text, std::string_view start) { return text.substr(0, start.size()) == start; }
bool contains(std::string_view text, std::string_view part) { return text.find(part) != text.npos; }

std::string numbered(uint32_t number, std::string_view gcode) {
  std::string line = "N" + std::to_string(number) + " " + std::string(gcode);
  uint8_t checksum = 0;
  for (const char c : line) checksum ^= uint8_t(c);
  return line + "*" + std::to_string(checksum) + "\n";
}

// Marlin ends the file at any line with M29 in it, wherever that is.
bool endsTheFile(std::string_view gcode) {
  const size_t at = gcode.find("M29");
  return at != gcode.npos && (at + 3 == gcode.size() || gcode[at + 3] < '0' || gcode[at + 3] > '9');
}

}  // namespace

void TextUpload::start(std::string_view name, Packing, uint32_t now) {
  now_ = now;
  name_ = name;
  error_.clear();
  number_ = read_ = acknowledged_ = 0;
  at_ = 0;
  line_.clear();
  saving_ = saved_ = finished_ = resending_ = lineReady_ = comment_ = false;
  enter(Phase::number);
}

void TextUpload::enter(Phase phase) {
  phase_ = phase;
  since_ = now_;
  tries_ = 0;
  switch (phase) {
    case Phase::idle:
      releaseAll();
      return port_.uploadEnded(error_);
    case Phase::number: return push("M110 N0");
    case Phase::open: return push("M28 " + name_);
    case Phase::data: return port_.uploadReady(Block::MAX_DATA);
    case Phase::close:
    case Phase::stop: return push("M29");
    case Phase::find:
      releaseAll();
      found_ = false;
      resending_ = true;
      return;
    case Phase::remove: return port_.serialWrite("M30 " + name_ + "\n");
  }
}

void TextUpload::fail(std::string_view reason) {
  if (phase_ >= Phase::find) return enter(Phase::idle);
  error_ = reason;
  // Once Marlin may have the file open, every line goes into it until M29. That needs the right line number.
  enter(phase_ == Phase::number ? Phase::idle : Phase::find);
}

void TextUpload::cancel(std::string_view reason) {
  if (active() && phase_ < Phase::find) fail(reason);
}

// Goes on when all lines of this phase have arrived.
void TextUpload::progress() {
  if (phase_ == Phase::data) fillWindow();
  if (!window_.empty() || resending_) return;
  switch (phase_) {
    case Phase::number: return enter(Phase::open);
    case Phase::open:
      // Without an open file, Marlin would execute the lines instead of saving them.
      return saving_ ? enter(Phase::data) : fail("The printer cannot write the file");
    case Phase::data:
      if (finished_ && !lineReady_ && blocks_.empty()) enter(Phase::close);
      return;
    case Phase::close: return saved_ ? enter(Phase::idle) : fail("The printer did not save the file");
    // Never opened: a file with this name is an older one of the user.
    case Phase::stop: return enter(saving_ ? Phase::remove : Phase::idle);
    default: return;
  }
}

void TextUpload::push(std::string_view gcode) {
  if (window_.empty()) since_ = now_;
  window_.push_back({numbered(number_++, gcode), read_});
  onTheWay_ += window_.back().text.size();
  port_.serialWrite(window_.back().text);
}

void TextUpload::add(Block *block) {
  if (phase_ != Phase::data || !block->size) return port_.release(block);
  blocks_.push_back(block);
  progress();
}

void TextUpload::finish() {
  finished_ = true;
  if (phase_ == Phase::data) progress();
}

// Reads the next line that is not empty into line_, without comments and spaces around it.
bool TextUpload::readLine() {
  while (!lineReady_) {
    bool end = false;
    if (blocks_.empty()) {
      if (!finished_ || line_.empty()) return false;
      end = true;  // the last line has no line break
    } else {
      Block *block = blocks_.front();
      const char c = block->data()[at_++];
      read_++;
      if (at_ == block->size) {
        at_ = 0;
        blocks_.pop_front();
        port_.release(block);
      }
      if (c == '\n' || c == '\r')
        end = true;
      else if (c == ';')
        comment_ = true;
      else if (!comment_ && line_.size() < MAX_LINE && !(line_.empty() && (c == ' ' || c == '\t')))
        line_ += c;
    }
    if (!end) continue;
    comment_ = false;
    while (!line_.empty() && (line_.back() == ' ' || line_.back() == '\t')) line_.pop_back();
    if (endsTheFile(line_)) line_.clear();
    lineReady_ = !line_.empty();
  }
  return true;
}

void TextUpload::fillWindow() {
  while (!resending_ && readLine()) {
    const size_t size = numbered(number_, line_).size();
    if (!window_.empty() && onTheWay_ + size > WINDOW) return;
    push(line_);
    line_.clear();
    lineReady_ = false;
  }
}

void TextUpload::acknowledge() {
  if (window_.empty()) return;
  onTheWay_ -= window_.front().text.size();
  acknowledged_ = window_.front().end;
  window_.pop_front();
}

// Marlin has every line before this number, and dropped what came after.
void TextUpload::rewind(uint32_t number) {
  since_ = now_;
  if (phase_ == Phase::find) {
    number_ = number;
    found_ = true;
  } else if (phase_ != Phase::number) {
    const uint32_t first = number_ - window_.size();
    if (number < first || number > number_) return fail("The printer lost track of the file");
    for (uint32_t i = first; i < number; i++) acknowledge();
  }
  resending_ = true;
}

// A line with a number that cannot be right: Marlin drops it and says which one it wants.
void TextUpload::askNumber() {
  since_ = now_;
  if (++tries_ > (phase_ >= Phase::find ? CLEANUP_TRIES : MAX_TRIES)) return fail("The printer does not answer");
  port_.serialWrite("\n" + numbered(number_ + 1000, "M105"));
}

void TextUpload::onLine(std::string_view line) {
  if (phase_ == Phase::idle) return;
  if (line == "start") {
    error_ = "The printer restarted";
    return enter(Phase::idle);
  }
  if (startsWith(line, "echo:busy")) since_ = now_;
  if (startsWith(line, "Writing to file")) saving_ = true;
  if (startsWith(line, "Done saving file")) saved_ = true;
  if (phase_ < Phase::find) {
    if (contains(line, "error writing to file")) return fail("The printer cannot write the file. Is the card full?");
    if (phase_ == Phase::open && contains(line, "open failed")) return fail("The printer cannot open the file");
  }
  if (startsWith(line, "Resend:")) return rewind(strtoul(std::string(line.substr(7)).c_str(), nullptr, 10));
  if (line != "ok" && !startsWith(line, "ok ")) return;
  since_ = now_;
  if (resending_) return;  // each "Resend" has an "ok" too
  if (phase_ == Phase::remove) return enter(Phase::idle);
  if (window_.empty()) return;
  tries_ = 0;
  acknowledge();
  progress();
}

void TextUpload::tick(uint32_t now) {
  now_ = now;
  const uint32_t waited = now_ - since_;
  if (phase_ == Phase::idle) return;
  if (resending_) {
    if (waited < QUIET_MS) return;
    resending_ = false;
    if (phase_ == Phase::find) return found_ ? enter(Phase::stop) : askNumber();
    if (++tries_ > MAX_TRIES) return fail("The printer keeps asking for the same line. Is it too long for it?");
    since_ = now_;
    for (const auto &sent : window_) port_.serialWrite(sent.text);
    return progress();
  }
  if (phase_ == Phase::remove) {
    if (waited >= ANSWER_MS) enter(Phase::idle);
  } else if ((!window_.empty() || phase_ == Phase::find) && waited >= ANSWER_MS)
    askNumber();
}

void TextUpload::releaseAll() {
  window_.clear();
  onTheWay_ = 0;
  for (auto *block : blocks_) port_.release(block);
  blocks_.clear();
}

}  // namespace marlink
