// Everything Marlink knows about a Marlin printer, without any platform code.
// Not thread safe: the platform calls it from one task.
#pragma once
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "file_list.hpp"
#include "generated/protocol.hpp"
#include "text_upload.hpp"
#include "upload.hpp"

namespace marlink {

// Kept through restarts. 0: none.
struct BaudSettings {
  uint32_t fixed = 0;  // somebody chose it: no other one is tried
  uint32_t last = 0;   // where Marlin answered the last time
};

// What the core needs from the board it runs on.
class Platform : public Upload::Port {
 public:
  virtual void setBaudRate(uint32_t rate) = 0;
  virtual BaudSettings loadBaudSettings() = 0;
  virtual void saveBaudSettings(const BaudSettings &settings) = 0;
  // To every connected web client.
  virtual void broadcast(const std::string &json) = 0;
  // The same for ever, different for every device, like a UUID.
  virtual std::string deviceId() = 0;
  virtual void setWifi(std::string_view name, std::string_view password) = 0;
};

class Marlink : private Upload::Port {
 public:
  explicit Marlink(Platform &platform, bool setup);

  void onSerial(std::string_view data);
  void onClientMessage(std::string_view message);
  void onClientConnected();

  // Uploads: start, then add blocks from Platform::uploadReady() on, then finish or cancel. Platform::uploadEnded()
  // always comes in the end. Whether to print the file can come after it, so only finishUpload() asks for that.
  void startUpload(std::string_view name, uint32_t size, Packing packing);
  void finishUpload(bool print);
  void cancelUpload(std::string_view reason);
  Upload &upload() { return *upload_; }

  // The state as everybody sees it. It holds until the next call.
  const State &shown();
  std::string deviceId() { return platform_.deviceId(); }

  // Call it often (every 10 ms or so) with a millisecond clock.
  void tick(uint32_t now);

 private:
  struct Line {
    std::string text;
    bool quiet;  // my own polling: not shown in the terminal
  };

  // Upload::Port
  void serialWrite(std::string_view data) override { platform_.serialWrite(data); }
  void sendPacket(const uint8_t *packet, size_t size) override { platform_.sendPacket(packet, size); }
  bool leaveSpi() override;
  void release(Block *block) override { platform_.release(block); }
  void uploadReady(size_t blockSize) override { platform_.uploadReady(blockSize); }
  void uploadEnded(std::string_view error) override;

  bool uploading() const { return request_.has_value(); }
  void onLine(std::string_view line);
  void onAnswer();
  void parseHeaters(std::string_view line);
  void parseFile(std::string_view line);
  void parseIdentity(std::string_view line);
  void send(std::string_view gcode, bool quiet = false);
  void sendNext();
  void sendFirst();
  void followPrompt(std::string_view line);
  void askToGoOn(bool waits);
  // Tells Marlin to go on when it waits for the user or for a temperature.
  void endWait();
  bool hasButton(std::string_view name) const;
  void answer(std::string_view name);
  // Waits for its turn, not sent yet.
  bool isQueued(std::string_view gcode) const;
  void print(std::string_view path);
  void remove(std::string_view path);
  void poll();
  void useBaudRate(uint32_t rate);
  uint32_t nextBaudRate();
  void chooseBaudRate(std::string_view choice);
  void endJob(State::Last::Result result);
  void parseTimeLeft(std::string_view line);
  void forgetPrinter();
  void onAcknowledged(const std::string &gcode);
  void log(char direction, std::string_view line);
  void publish();
  void publishFiles();

  Platform &platform_;
  uint32_t now_ = 0;

  State state_;  // what the printer says
  State shown_;  // with the upload added. It lives here because the stack of a small chip has no room for it
  FileList files_;

  // Serial: one line at a time, the next one after Marlin's "ok".
  std::string partial_;
  Queue<Line> queue_;  // front: the line in flight, if inFlight_
  bool inFlight_ = false;
  bool missedAnswer_ = false;
  uint32_t uploadedAt_ = uint32_t(-1000);   // when the last upload ended
  uint32_t cancelledAt_ = uint32_t(-1000);  // when M524 was answered
  uint32_t aliveAt_ = 0;  // last sign that Marlin still works on the line in flight

  // When each thing was last heard from Marlin. poll() asks for whatever is too old, so it makes no difference
  // whether Marlin reports by itself.
  uint32_t heatersAt_ = 0, jobAt_ = 0, identityAt_ = 0;
  BaudSettings baud_;
  uint32_t baudRate_ = 0;                           // in use now
  size_t triedRate_ = std::size(BAUD_RATES) - 1;  // the search goes on after this one
  bool askedBinary_ = false;  // looking for the printer, and waiting whether it is in binary mode
  uint32_t askedBinaryAt_ = 0;
  // What this Marlin can do, from M115.
  bool binaryTransfer_ = false, longNames_ = false;
  bool canReport_ = false, reporting_ = false;  // the temperatures, without being asked

  // The upload that is wanted, from startUpload() until it ended. It starts once Marlin answered the G-code before it.
  struct UploadRequest {
    std::string name;
    uint32_t size;
    Packing packing;
    bool print = false;
  };
  std::optional<UploadRequest> request_;
  BinaryUpload binaryUpload_{*this};
  TextUpload textUpload_{*this};
  Upload *upload_ = &binaryUpload_;  // the one that fits this Marlin

  bool identified_ = false, filesWanted_ = false, listing_ = false;
  // M27 says the same while printing and paused. Paused holds until the position moves away from pausedAt_.
  bool pausedAtKnown_ = false;
  State::Question asking_;  // Marlin's question while its lines come in. Complete, it goes into the state.
  bool ownQuestion_ = false;  // the one in the state is mine, not Marlin's
  uint32_t pausedAt_ = 0;
  bool fileAsked_ = false;
  std::vector<std::string> removing_;  // the files to delete once Marlin says that it does not print
  uint32_t speed_ = 0, speedAskedAt_ = 0;  // percent, from M220
  std::string openedFile_;  // the last one Marlin opened, as it calls it
  // The print's time is counted here. Marlin is asked only about a print that was running before I came: its answer to
  // M31 also covers the message on the printer's screen.
  bool jobKnown_ = false;
  uint32_t printingMs_ = 0;
  uint32_t slicerLeftMs_ = 0;  // what the slicer says, at normal speed. 0: nothing

  // The last state sent. Comparing with it is the only change detection.
  uint64_t published_ = 0;  // a hash of the last state sent, which takes 1 KB less than the text
  uint32_t publishedAt_ = 0;
};

}  // namespace marlink
