// Everything Marlink knows about a Marlin printer, without any platform code.
// Not thread safe: the platform calls it from one task.
#pragma once
#include <deque>
#include <string>
#include <string_view>
#include <vector>

#include "generated/protocol.hpp"

namespace marlink {

// What the core needs from the board it runs on.
class Platform {
 public:
  virtual ~Platform() = default;
  virtual void serialWrite(std::string_view data) = 0;
  // The printer does not answer: try the next baud rate.
  virtual void nextBaudRate() = 0;
  // To every connected web client.
  virtual void broadcast(const std::string &json) = 0;
  virtual void setWifi(std::string_view name, std::string_view password) = 0;
};

class Marlink {
 public:
  explicit Marlink(Platform &platform, bool setup);

  void onSerial(std::string_view data);
  void onClientMessage(std::string_view message);
  void onClientConnected();
  // Call it often (every 10 ms or so) with a millisecond clock.
  void tick(uint32_t now);

 private:
  struct Line {
    std::string text;
    bool quiet;  // my own polling: not shown in the terminal
  };

  void onLine(std::string_view line);
  void parseHeaters(std::string_view line);
  void parseFile(std::string_view line);
  void parseIdentity(std::string_view line);
  void send(std::string_view gcode, bool quiet = false);
  void sendNext();
  void poll();
  void forgetPrinter();
  void onAcknowledged(const std::string &gcode);
  void log(char direction, std::string_view line);
  void publish();
  void publishFiles();

  Platform &platform_;
  uint32_t now_ = 0;

  State state_;
  std::vector<File> files_;

  // Serial: one line at a time, the next one after Marlin's "ok".
  std::string partial_;
  std::deque<Line> queue_;  // front: the line in flight, if inFlight_
  bool inFlight_ = false;
  uint32_t aliveAt_ = 0;  // last sign that Marlin still works on the line in flight

  // When each thing was last heard from Marlin. poll() asks for whatever is too old, so it makes no difference
  // whether Marlin reports by itself.
  uint32_t heatersAt_ = 0, jobAt_ = 0, identityAt_ = 0;
  bool identified_ = false, filesWanted_ = false, listing_ = false;
  // M27 says the same while printing and paused. Paused holds until the position moves away from pausedAt_.
  bool pausedAtKnown_ = false;
  uint32_t pausedAt_ = 0;
  bool fileAsked_ = false;

  // The last state sent. Comparing with it is the only change detection.
  std::string published_;
  uint32_t publishedAt_ = 0;
};

}  // namespace marlink
