// Unpacks files from gcode-compress (https://github.com/dbuezas/gcode-compress) while they arrive. This board writes the
// card itself, so it does what Marlin does for the ESP32.
#pragma once
#include <algorithm>
#include <memory>
#include <new>
#include <string>

#include "../core/upload.hpp"
#include "fast_hsd.h"
#include "gcode_delta.h"

namespace marlink {

class Unpacker {
  static constexpr uint8_t MAX_WINDOW = 13;  // 8 KB of RAM, the most that is free
  struct Heatshrink {
    FastHSD<MAX_WINDOW> decoder;
    uint8_t out[1024];
  };
  std::unique_ptr<Heatshrink> heatshrink_;
  std::unique_ptr<GCodeDelta> delta_;

 public:
  // Empty: it can unpack this.
  std::string start(const Packing &packing) {
    if (!packing.compressor) return "";
    if (packing.compressor == 'H') {
      if (!FastHSD<MAX_WINDOW>::fits(packing.window, packing.lookahead)) return "This board unpacks heatshrink with a window of up to 13";
      heatshrink_.reset(new (std::nothrow) Heatshrink);
      if (!heatshrink_) return "Out of memory";
      heatshrink_->decoder.reset(packing.window, packing.lookahead);
    } else if (packing.compressor != 'N')
      return "This board has too little RAM for deflate: use gcode-compress --compressor=heatshrink --no-delta";
    if (packing.delta) {
      delta_.reset(new (std::nothrow) GCodeDelta);
      if (!delta_) return "Out of memory";
      delta_->reset();
    }
    return "";
  }

  // put(data, size) takes the file's data, and returns false when it cannot. False: it could not, or the data is damaged.
  template <class Put>
  bool add(const uint8_t *data, size_t size, Put &&put) {
    const auto lines = [&](const uint8_t *from, size_t count) { return delta_ ? delta_->decode(from, count, put) : put(from, count); };
    if (!heatshrink_) return lines(data, size);
    for (;;) {
      size_t used;
      const size_t made = heatshrink_->decoder.decode(data, size, heatshrink_->out, sizeof heatshrink_->out, &used);
      data += used, size -= used;
      if (made && !lines(heatshrink_->out, made)) return false;
      if (made < sizeof heatshrink_->out) return true;  // it stopped because it needs more data
    }
  }

  // The file did not stop in the middle of something.
  bool complete() const { return !delta_ || delta_->finished(); }
};

}  // namespace marlink
