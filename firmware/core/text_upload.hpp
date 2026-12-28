// Writes a file to the SD card of any Marlin, with M28 and M29: G-code lines with numbers and checksums, so a damaged or
// lost one is noticed and sent again. Slower than the binary transfer, and comments are left out.
#pragma once
#include <deque>
#include <string>

#include "upload.hpp"

namespace marlink {

class TextUpload : public Upload {
 public:
  // Bytes on the way without an "ok". Marlin's receive buffer holds 127 unless it is built with a bigger one, and
  // Marlin does not empty it while it writes to the card.
  static constexpr size_t WINDOW = 127;

  using Upload::Upload;
  void start(std::string_view name, Packing packing, uint32_t now) override;
  void add(Block *block) override;
  void finish() override;
  void cancel(std::string_view reason) override;
  bool active() const override { return phase_ != Phase::idle; }
  uint32_t acknowledged() const override { return acknowledged_; }
  void onLine(std::string_view line) override;
  void tick(uint32_t now) override;

 private:
  // The order of a good upload, then the clean-up after a failure.
  enum class Phase : uint8_t { idle, number, open, data, close, find, stop, remove };
  struct Sent {
    std::string text;
    uint32_t end;  // where its line ends in the file
  };

  void enter(Phase phase);
  void fail(std::string_view reason);
  void progress();
  void push(std::string_view gcode);
  void fillWindow();
  bool readLine();
  void acknowledge();
  void rewind(uint32_t number);
  void askNumber();
  void releaseAll();

  Phase phase_ = Phase::idle;
  std::string name_, error_;
  uint32_t now_ = 0, since_ = 0;  // since_: the last sign of life
  uint32_t number_ = 0;           // of the next new line
  uint8_t tries_ = 0;
  bool resending_ = false;  // Marlin asked for lines again: first let it finish answering the old ones
  bool found_ = false;  // Marlin said which line number it wants
  bool saving_ = false, saved_ = false, finished_ = false;
  std::deque<Sent> window_;
  size_t onTheWay_ = 0;
  std::deque<Block *> blocks_;
  size_t at_ = 0;       // in the first block
  std::string line_;    // read from the file, not sent yet
  bool lineReady_ = false, comment_ = false;
  uint32_t read_ = 0, acknowledged_ = 0;
};

}  // namespace marlink
