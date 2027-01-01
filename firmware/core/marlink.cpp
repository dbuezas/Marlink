#include "marlink.hpp"

#include <algorithm>
#include <cstdlib>

#include "../Configuration.h"

namespace marlink {
namespace {

constexpr uint32_t REFRESH_MS = 2500;           // ask again for anything older than this
constexpr uint32_t CANCEL_MS = 200;  // after M524, Marlin drops the commands that wait in its queue
constexpr uint32_t ANSWER_TIMEOUT_MS = 5000;   // Marlin says "busy" every 2 s during long commands
constexpr uint32_t BINARY_ANSWER_MS = 100;
constexpr uint32_t DISCOVERY_TIMEOUT_MS = 1500; // the same while looking for a printer
constexpr uint32_t PUBLISH_MS = 250;
constexpr uint32_t NEXT_FILE_MS = 1000;  // after an upload, there is often another one
constexpr size_t MAX_LINE = 512;
constexpr size_t MAX_QUEUE = 64;

// For whoever goes through the list of files, one at a time. Too big for the stack of a small chip.
File file;

bool startsWith(std::string_view text, std::string_view start) { return text.substr(0, start.size()) == start; }
bool contains(std::string_view text, std::string_view part) { return text.find(part) != text.npos; }

std::string_view trim(std::string_view text) {
  while (!text.empty() && uint8_t(text.front()) <= ' ') text.remove_prefix(1);
  while (!text.empty() && uint8_t(text.back()) <= ' ') text.remove_suffix(1);
  return text;
}

bool isGcode(std::string_view name) {
  const size_t dot = name.rfind('.');
  if (dot == name.npos) return false;
  std::string type(name.substr(dot + 1));
  for (char &c : type)
    if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
  return type == "gcode" || type == "gco" || type == "g";
}

// The text between two marks, or to the end of the line.
std::string_view between(std::string_view text, std::string_view start, std::string_view end) {
  const size_t at = text.find(start);
  if (at == text.npos) return {};
  text.remove_prefix(at + start.size());
  return trim(text.substr(0, text.find(end)));
}

// The value of a field of M115's answer, "KEY:value OTHER_KEY:value". Values may contain spaces and colons, and which
// fields there are depends on Marlin's version: a value ends at the next word in capitals with a colon.
std::string_view fieldOf(std::string_view text, std::string_view key) {
  const auto value = between(text, key, "\n");
  for (size_t space = value.find(' '); space != value.npos; space = value.find(' ', space + 1)) {
    size_t end = space + 1;
    while (end < value.size() && ((value[end] >= 'A' && value[end] <= 'Z') || value[end] == '_')) end++;
    if (end > space + 2 && end < value.size() && value[end] == ':') return value.substr(0, space);
  }
  return value;
}

// FNV-1a. Never 0.
uint64_t hashOf(std::string_view text) {
  uint64_t hash = 0xcbf29ce484222325;
  for (const char c : text) hash = (hash ^ uint8_t(c)) * 0x100000001b3;
  return hash | 1;
}

bool isDigit(char c) { return c >= '0' && c <= '9'; }

uint32_t toCount(std::string_view text) { return strtoul(std::string(text).c_str(), nullptr, 10); }

// "1d 2h 3m 4s"
uint32_t toSeconds(std::string_view text) {
  uint32_t seconds = 0, number = 0;
  for (const char c : text) {
    if (isDigit(c)) {
      number = number * 10 + (c - '0');
      continue;
    }
    seconds += number * (c == 'y' ? 31536000 : c == 'd' ? 86400 : c == 'h' ? 3600 : c == 'm' ? 60 : c == 's' ? 1 : 0);
    if (c != ' ') number = 0;
  }
  return seconds;
}

// Marlin's emergency parser acts on these at once, even when it is busy.
bool isEmergency(std::string_view gcode) {
  for (const auto code : {"M108", "M112", "M410", "M876"})
    if (startsWith(gcode, code) && (gcode.size() == 4 || !isDigit(gcode[4]))) return true;
  return false;
}

template <class Work>
void eachLine(std::string_view text, Work work) {
  while (!text.empty()) {
    const size_t end = text.find('\n');
    const auto line = trim(text.substr(0, end));
    if (!line.empty()) work(line);
    if (end == text.npos) break;
    text.remove_prefix(end + 1);
  }
}

}  // namespace

Marlink::Marlink(Platform &platform, bool setup) : platform_(platform) {
  state_.version = VERSION;
  state_.setup = setup;
  baud_ = platform_.loadBaudSettings();
  useBaudRate(nextBaudRate());
}

void Marlink::useBaudRate(uint32_t rate) {
  baudRate_ = rate;
  platform_.setBaudRate(rate);
}

// The last one that worked comes first, and again after every other one: when both are switched on together, Marlin
// takes longer to start than Marlink.
uint32_t Marlink::nextBaudRate() {
  if (baud_.fixed) return baud_.fixed;
  if (baud_.last && baudRate_ != baud_.last) return baud_.last;
  do triedRate_ = (triedRate_ + 1) % std::size(BAUD_RATES);
  while (BAUD_RATES[triedRate_] == baud_.last);
  return BAUD_RATES[triedRate_];
}

void Marlink::chooseBaudRate(std::string_view choice) {
  if (uploading()) return;
  const uint32_t rate = choice == "auto" ? 0 : toCount(choice);
  if (rate && std::find(std::begin(BAUD_RATES), std::end(BAUD_RATES), rate) == std::end(BAUD_RATES)) return;
  if (!rate && choice != "auto") return;
  baud_.fixed = rate;
  platform_.saveBaudSettings(baud_);
  if (!rate || rate == baudRate_) return;
  forgetPrinter();
  askedBinary_ = false;
  useBaudRate(rate);
}

void Marlink::onSerial(std::string_view data) {
  for (const char c : data) {
    if (c == '\n') {
      const std::string line(trim(partial_));
      partial_.clear();
      if (!line.empty()) onLine(line);
    } else if (c && partial_.size() < MAX_LINE)  // noise can look like a 0, which would break the list of files
      partial_ += c;
  }
}

void Marlink::onLine(std::string_view line) {
  // "Error:Heating failed, system stopped! Heater_ID: E0", then "Error:Printer halted. kill() called!"
  if (startsWith(line, "Error:") && (contains(line, "system stopped!") || contains(line, "kill() called"))) {
    if (state_.halted.empty()) state_.halted = line.substr(6);
    endJob(State::Last::Result::failed);
  }
  // The line that a restart cut has no end: "ok1start".
  if (upload_->active() && line.size() > 5 && line.substr(line.size() - 5) == "start") line = "start";
  if (upload_->active() && line != "start") return upload_->onLine(line);
  if (askedBinary_ && binaryUpload_.leaveBinary(line)) {
    askedBinary_ = false;  // so this is the right baud rate: ask again who is there
    return;
  }
  if (line == "start") {  // Marlin restarted
    endJob(State::Last::Result::failed);
    forgetPrinter();
    state_.halted = "";
    log('<', line);
    if (upload_->active())
      upload_->onLine(line);
    else if (uploading())
      uploadEnded("The printer restarted");
    return;
  }
  const bool ok = line == "ok" || startsWith(line, "ok ");
  const bool heaters = contains(line, "T:") && contains(line, " /");
  // While it waits for a temperature, Marlin prints "W:" instead of "busy".
  const bool heating = contains(line, " W:");
  if (startsWith(line, "echo:busy") || heating) aliveAt_ = now_;
  followPrompt(line);
  if (startsWith(line, "echo:busy")) askToGoOn(startsWith(line, "echo:busy: paused for user"));
  // Marlin reads no other command while it waits, for example with the head parked after M25. So answer its questions,
  // as often as it asks, while a command that needs an end of the wait is queued.
  const bool forUser =
      startsWith(line, "echo:busy: paused for user") || (startsWith(line, "//action:prompt_show") && hasButton("Continue"));
  if ((forUser && isQueued("M24")) || ((forUser || heating) && isQueued("M524"))) endWait();

  // The terminal shows answers to what people sent, and news. Not my polling, nor what Marlin reports by itself.
  const bool asked = inFlight_ && !queue_.front().quiet;
  const bool progress = contains(line, "M73 Progress:");
  const bool report = (heaters && !ok) || (progress && !asked) || startsWith(line, "echo:busy") || (contains(line, " Count X:") && !asked);
  const bool quiet = report || (inFlight_ && !asked);
  if (!quiet) log('<', line);

  if (heaters)
    parseHeaters(line);
  else if (line == "Begin file list") {
    files_.clear();
    listing_ = true;
  } else if (line == "End file list") {
    listing_ = false;
    publishFiles();
  } else if (listing_)
    parseFile(line);
  else if (startsWith(line, "FR:"))
    speed_ = toCount(line.substr(3));
  else if (progress)
    parseTimeLeft(line);
  else if (contains(line, "FIRMWARE_NAME:"))
    parseIdentity(line);
  else if (startsWith(line, "Cap:BINARY_FILE_TRANSFER:"))
    binaryTransfer_ = line.back() == '1';
  else if (startsWith(line, "Cap:AUTOREPORT_TEMP:"))
    canReport_ = line.back() == '1';
  else if (startsWith(line, "Cap:LFN_WRITE:"))
    longNames_ = line.back() == '1';
  else if (contains(line, "Print time: "))
    printingMs_ = toSeconds(between(line, "Print time: ", "\n")) * 1000;
  else if (contains(line, "SD printing byte ")) {
    if (!removing_.empty()) log('!', "Not deleted, the printer prints");
    removing_.clear();
    if (!jobKnown_) send("M31", true);
    jobKnown_ = true;
    const auto position = between(line, "SD printing byte ", "/");
    state_.job.done = toCount(position);
    state_.job.total = toCount(between(line, "/", " "));
    jobAt_ = now_;
    auto &status = state_.job.status;
    if (status == State::Job::Status::none) status = State::Job::Status::printing;
    if (status == State::Job::Status::paused) {
      if (!pausedAtKnown_) {
        pausedAt_ = state_.job.done;
        pausedAtKnown_ = true;
      } else if (state_.job.done != pausedAt_)
        status = State::Job::Status::printing;
    }
  } else if (contains(line, "Not SD printing") || contains(line, "Done printing file")) {
    // Without "Done", somebody cancelled it at the printer.
    endJob(contains(line, "Done") ? State::Last::Result::finished : State::Last::Result::cancelled);
    fileAsked_ = false;
    jobKnown_ = true;
    printingMs_ = 0;
    jobAt_ = now_;
    if (contains(line, "Not SD printing"))
      for (const auto &path : std::exchange(removing_, {})) send("M30 " + path);
  } else if (startsWith(line, "File opened: ")) {
    openedFile_ = between(line, "File opened: ", " Size:");
  } else if (startsWith(line, "Current file: ")) {
    const auto names = between(line, "Current file: ", "\n");
    const size_t space = names.find(' ');  // the long name follows the 8.3 one
    state_.job.file = space == names.npos ? names : trim(names.substr(space));
  } else if (startsWith(line, "//action:pause")) {
    state_.job.status = State::Job::Status::paused;
    pausedAtKnown_ = false;
  } else if (startsWith(line, "//action:resume")) {
    if (state_.job.status == State::Job::Status::paused) state_.job.status = State::Job::Status::printing;
  } else if (contains(line, "SD card ok") || startsWith(line, "Done saving file") || startsWith(line, "File deleted"))
    filesWanted_ = true;
  else if (contains(line, "SD card released")) {
    files_.clear();
    publishFiles();
  }

  if (ok) state_.question = {};  // it reads commands again, so somebody answered at the printer
  if (ok && inFlight_) onAnswer();
}

// The command in flight is done.
void Marlink::onAnswer() {
  const std::string gcode = queue_.front().text;
  queue_.pop_front();
  inFlight_ = missedAnswer_ = false;
  state_.connected = true;
  onAcknowledged(gcode);
  sendNext();
}

void Marlink::onAcknowledged(const std::string &gcode) {
  if (gcode == "M25" && state_.job.status == State::Job::Status::printing) {
    state_.job.status = State::Job::Status::paused;
    pausedAtKnown_ = false;
  }
  // A new print may heat first, and then M27 has no answer for minutes.
  if (gcode == "M24" && (state_.job.status == State::Job::Status::paused || !openedFile_.empty()))
    state_.job.status = State::Job::Status::printing;
  if (gcode == "M524") {
    cancelledAt_ = now_;
    endJob(State::Last::Result::cancelled);  // Marlin may home now, and answers M27 only after that
  }
  if (startsWith(gcode, "M220 ")) speedAskedAt_ = now_ - REFRESH_MS;
  if (gcode == "M24" || gcode == "M25" || gcode == "M524") jobAt_ = now_ - REFRESH_MS;
}

// "ok T:210.0 /210.0 B:60.0 /60.0 T0:210.0 /210.0 T1:25.0 /0.0 @:0 B@:0"
void Marlink::parseHeaters(std::string_view line) {
  decltype(state_.heaters) heaters;
  const bool several = contains(line, "T1:");
  for (size_t at = 0; at < line.size();) {
    const size_t colon = line.find(':', at);
    if (colon == line.npos) break;
    size_t start = colon;
    while (start > at && line[start - 1] != ' ') start--;
    const auto id = line.substr(start, colon - start);
    const std::string rest(line.substr(colon + 1, 32));
    char *end;
    const float current = strtof(rest.c_str(), &end);
    at = colon + 1;
    while (*end == ' ') end++;
    if (end == rest.c_str() || *end != '/') continue;  // powers ("@:127") have no target
    // With several hotends "T:" repeats the active one; with one, "T0:" may repeat "T:".
    if (id == (several ? "T" : "T0")) continue;
    if (auto *heater = heaters.add()) {
      heater->id = id;
      heater->current = current;
      heater->target = strtof(end + 1, nullptr);
    }
  }
  state_.heaters = heaters;
  heatersAt_ = now_;
}

// "DIR/FILE~1.GCO 12345 Dir/File with a long name.gcode"
void Marlink::parseFile(std::string_view line) {
  const size_t space = line.find(' ');
  if (space == line.npos || files_.size() >= MAX_FILES) return;
  auto rest = trim(line.substr(space));
  const size_t digits = rest.find_first_not_of("0123456789");
  if (!digits || rest.empty()) return;
  file.path = line.substr(0, space);
  file.size = toCount(rest.substr(0, digits));
  const auto longName = digits == rest.npos ? std::string_view{} : trim(rest.substr(digits));
  file.name = longName.empty() ? line.substr(0, space) : longName;
  files_.add(file);
}

void Marlink::parseIdentity(std::string_view line) {
  state_.firmware = fieldOf(line, "FIRMWARE_NAME:");
  state_.machine = fieldOf(line, "MACHINE_TYPE:");
  state_.halted = "";
  identified_ = true;
  filesWanted_ = true;
  if (baud_.last != baudRate_) {
    baud_.last = baudRate_;
    platform_.saveBaudSettings(baud_);
  }
}

void Marlink::endJob(State::Last::Result result) {
  const auto &job = shown().job;  // it knows the name in any case
  if (job.status == State::Job::Status::printing || job.status == State::Job::Status::paused) {
    state_.last.file = job.file;
    state_.last.result = result;
    state_.last.elapsed = printingMs_ / 1000;
  }
  state_.job = {};
  slicerLeftMs_ = 0;
}

// "echo: M73 Progress: 12%; Time left: 31m;". The slicer writes it into the file about once a minute, with M73, and knows
// better than anybody how long the rest takes at normal speed.
void Marlink::parseTimeLeft(std::string_view line) {
  constexpr uint32_t MINUTE = 60000;
  if (!contains(line, "Time left: ")) return;
  const uint32_t minutes = toCount(between(line, "Time left: ", "m"));
  if (minutes)
    slicerLeftMs_ = minutes * MINUTE + MINUTE / 2;  // it is cut to whole minutes
  else if (slicerLeftMs_)  // else the slicer does not say it
    slicerLeftMs_ = std::min(slicerLeftMs_, MINUTE / 2);
}

void Marlink::forgetPrinter() {
  const auto setup = state_.setup;
  const auto halted = state_.halted;
  static State::Last last;  // too big for a small stack
  last = state_.last;
  state_ = {};
  state_.halted = halted;
  state_.last = last;
  state_.version = VERSION;
  state_.setup = setup;
  queue_.clear();  // an old "print" must not start when the printer comes back
  binaryTransfer_ = longNames_ = canReport_ = reporting_ = false;
  printingMs_ = slicerLeftMs_ = 0;
  speed_ = 0;
  asking_ = {};
  removing_.clear();
  jobKnown_ = false;
  inFlight_ = missedAnswer_ = identified_ = filesWanted_ = listing_ = fileAsked_ = pausedAtKnown_ = false;
}

void Marlink::send(std::string_view gcode, bool quiet) {
  if (isEmergency(gcode)) {
    const bool transfer = upload_->active();  // Marlin does not see G-code during one: first it has to end
    if (transfer) queue_.insert(queue_.begin() + inFlight_, {std::string(gcode), false});
    if (uploading()) cancelUpload("Stopped by " + std::string(gcode));
    if (transfer) return;
    log('>', gcode);
    platform_.serialWrite(std::string(gcode) + "\n");
    return;
  }
  if (queue_.size() >= MAX_QUEUE) {
    log('!', "Too many commands waiting, dropped: " + std::string(gcode));
    return;
  }
  queue_.push_back({std::string(gcode), quiet});
  sendNext();
}

// "//action:prompt_begin Paused", "//action:prompt_button PurgeMore", "//action:prompt_button Continue", "//action:prompt_show"
void Marlink::followPrompt(std::string_view line) {
  constexpr std::string_view BEGIN = "//action:prompt_begin", BUTTON = "//action:prompt_button ";
  if (startsWith(line, BEGIN) || startsWith(line, "//action:prompt_end")) {
    asking_ = state_.question = {};
    if (startsWith(line, BEGIN)) asking_.text = trim(line.substr(BEGIN.size()));
  } else if (startsWith(line, BUTTON)) {
    if (auto *button = asking_.buttons.add()) button->name = trim(line.substr(BUTTON.size()));
  } else if (startsWith(line, "//action:prompt_show")) {
    // Marlin does not wait for these: a mere message, and a pause, which has its own button here.
    const auto &buttons = asking_.buttons;
    const std::string_view only = buttons.size == 1 ? buttons.items[0].name : std::string_view{};
    if (only != "Dismiss" && only != "Resume") {
      state_.question = asking_;
      ownQuestion_ = false;
    }
  }
}

// Without HOST_PROMPT_SUPPORT, Marlin only says that it waits, and not for what.
void Marlink::askToGoOn(bool waits) {
  auto &question = state_.question;
  if (!waits) {
    if (ownQuestion_) question = {};
  } else if (!question.buttons.size && state_.job.status != State::Job::Status::paused) {  // then there is "Resume"
    question.text = "The printer waits for you";
    question.buttons.add()->name = "Continue";
    ownQuestion_ = true;
  }
}

bool Marlink::hasButton(std::string_view name) const {
  for (const auto &button : state_.question.buttons)
    if (button.name == name) return true;
  return false;
}

// By name, because the question may have changed since somebody saw it.
void Marlink::answer(std::string_view name) {
  const auto &buttons = state_.question.buttons;
  for (size_t i = 0; i < buttons.size; i++) {
    if (buttons.items[i].name != name) continue;
    state_.question = {};
    return send(ownQuestion_ ? "M108" : "M876 S" + std::to_string(i));
  }
}

void Marlink::endWait() {
  if (hasButton("Continue")) return answer("Continue");
  send("M108");
}

bool Marlink::isQueued(std::string_view gcode) const {
  return std::any_of(queue_.begin() + inFlight_, queue_.end(), [&](const Line &line) { return line.text == gcode; });
}

void Marlink::sendNext() {
  if (inFlight_ || uploading() || queue_.empty() || now_ - cancelledAt_ < CANCEL_MS) return;
  sendFirst();
}

void Marlink::sendFirst() {
  inFlight_ = true;
  aliveAt_ = now_;
  const Line &line = queue_.front();
  if (!line.quiet) log('>', line.text);
  platform_.serialWrite(line.text + "\n");
}

bool Marlink::leaveSpi() {
  if (!platform_.leaveSpi()) return false;
  log('!', "No answer over SPI, uploading over serial");
  return true;
}

void Marlink::poll() {
  if (askedBinary_) {
    if (now_ - askedBinaryAt_ < BINARY_ANSWER_MS) return;
    askedBinary_ = false;
    if (!identified_) useBaudRate(nextBaudRate());
  }
  if (inFlight_) {
    // Marlin's emergency parser acts on M524 at once, and then it is among the commands that Marlin drops.
    if (queue_.front().text == "M524" && now_ - aliveAt_ >= CANCEL_MS) return onAnswer();
    if (now_ - aliveAt_ < (state_.connected ? ANSWER_TIMEOUT_MS : DISCOVERY_TIMEOUT_MS)) return;
    // Marlin drops waiting commands without an answer when a print is cancelled on its own screen.
    if (state_.connected && !missedAnswer_) {
      missedAnswer_ = true;
      queue_.pop_front();
      inFlight_ = false;
      return sendNext();
    }
    // Two in a row: lost bytes look the same as a printer that is off. Start over in both cases.
    const bool wasConnected = state_.connected;
    forgetPrinter();
    if (wasConnected) return;
    binaryUpload_.askWhetherBinary();
    askedBinaryAt_ = now_;
    askedBinary_ = true;
    return;
  }
  if (uploading()) {
    if (reporting_) {  // nothing between the answers of a transfer
      reporting_ = false;
      queue_.insert(queue_.begin(), {"M155 S0", true});
      return sendFirst();
    }
    if (!upload_->active()) upload_->start(request_->name, request_->packing, now_);
    return upload_->tick(now_);
  }
  if (!queue_.empty()) return sendNext();
  if (!identified_) {
    if (now_ - identityAt_ < DISCOVERY_TIMEOUT_MS) return;
    identityAt_ = now_;
    send("M115", true);
  } else if (canReport_ && !reporting_ && now_ - uploadedAt_ >= NEXT_FILE_MS) {
    // Then Marlin sends the temperatures by itself every 2 s, also during a long G28 or G29. Asking has to wait for its end.
    reporting_ = true;
    send("M155 S2", true);
  } else if (now_ - heatersAt_ >= REFRESH_MS)
    send("M105", true);
  else if (!jobKnown_ || now_ - jobAt_ >= REFRESH_MS)
    send("M27", true);
  else if (state_.job.status != State::Job::Status::none && now_ - speedAskedAt_ >= REFRESH_MS) {
    speedAskedAt_ = now_;
    send("M220", true);
  } else if (state_.job.status != State::Job::Status::none && !fileAsked_) {
    fileAsked_ = true;
    send("M27 C", true);
  } else if (filesWanted_ && state_.job.status == State::Job::Status::none && now_ - uploadedAt_ >= NEXT_FILE_MS) {
    // Not during a print: reading the directory competes with reading the G-code.
    filesWanted_ = false;
    send("M20 L", true);
  }
}

void Marlink::startUpload(std::string_view name, uint32_t size, Packing packing) {
  if (!identified_) return platform_.uploadEnded("The printer is not connected");
  if (uploading() || state_.job.status != State::Job::Status::none) return platform_.uploadEnded("The printer is busy");
  if (packing.compressor && !binaryTransfer_)
    return platform_.uploadEnded("This file is packed. Marlin needs BINARY_FILE_TRANSFER to unpack it");
  // As text, Marlin saves lines of G-code. A firmware would arrive damaged, and some boards install what they find.
  if (!binaryTransfer_ && !isGcode(name))
    return platform_.uploadEnded("Only .gcode, .gco and .g files. Marlin needs BINARY_FILE_TRANSFER for others");
  upload_ = binaryTransfer_ ? static_cast<Upload *>(&binaryUpload_) : &textUpload_;
  request_ = {cardName(name, longNames_), size, packing};
}

void Marlink::finishUpload(bool print) {
  if (request_) request_->print = print;
  upload_->finish();
}

void Marlink::cancelUpload(std::string_view reason) {
  if (upload_->active())
    upload_->cancel(reason);
  else if (uploading())
    uploadEnded(reason);
}

void Marlink::uploadEnded(std::string_view error) {
  const auto done = *request_;
  request_.reset();
  uploadedAt_ = now_;
  jobAt_ = heatersAt_ = now_ - REFRESH_MS;
  if (error.empty()) {
    filesWanted_ = true;
    log('<', "Uploaded " + done.name);
    if (done.print) print(done.name);
  } else
    log('!', "Upload failed: " + std::string(error));
  platform_.uploadEnded(error);
  sendNext();
}

void Marlink::print(std::string_view path) {
  if (uploading() || state_.job.status != State::Job::Status::none || path.empty() || contains(path, "\n")) return;
  send("M23 " + std::string(path));
  send("M24");
}

// Marlin closes the file it prints before it deletes one. So first ask whether it prints: somebody may just have started
// that at the printer.
void Marlink::remove(std::string_view path) {
  if (!state_.connected || uploading() || state_.job.status != State::Job::Status::none) return;
  if (std::any_of(queue_.begin(), queue_.end(), [](const Line &line) { return line.text == "M24"; })) return;
  for (FileList::Reader reader(files_); reader.next(file);)  // only what people can see
    if (file.path == path) {
      if (std::find(removing_.begin(), removing_.end(), path) == removing_.end()) removing_.emplace_back(path);
      return send("M27", true);
    }
}

void Marlink::onClientMessage(std::string_view message) {
  const size_t space = message.find(' ');
  const auto argument = space == message.npos ? std::string_view{} : message.substr(space + 1);
  switch (commandNamed(message.substr(0, space))) {
    case Command::gcode:
      eachLine(argument, [this](std::string_view line) { send(line); });
      break;
    case Command::print:
      print(argument);
      break;
    case Command::pause:
      send("M25");
      break;
    case Command::resume:
      send("M24");
      break;
    case Command::cancel:
      if (uploading())
        cancelUpload("Cancelled");
      else
        send("M524");
      break;
    case Command::answer:
      answer(argument);
      break;
    case Command::files:
      filesWanted_ = true;
      break;
    case Command::wifi: {
      const size_t end = argument.find('\n');
      // Only during the first setup: then a wrong password does no harm, since the own network comes back.
      if (state_.setup && end != argument.npos) platform_.setWifi(argument.substr(0, end), argument.substr(end + 1));
      break;
    }
    case Command::baud:
      chooseBaudRate(argument);
      break;
    case Command::remove:
      remove(argument);
      break;
    case Command::unknown:
      break;
  }
}

void Marlink::onClientConnected() {
  published_ = 0;
  publishedAt_ = now_ - PUBLISH_MS;
  publishFiles();
}

void Marlink::log(char direction, std::string_view line) {
  Json json;
  json.open('{');
  json.key("log");
  json.value(std::string(1, direction) + " " + std::string(line));
  json.close('}');
  platform_.broadcast(json.str());
}

// In parts, because a small chip has no room for all of it at once. Each fits into a network packet.
void Marlink::publishFiles() {
  constexpr size_t PART = 1000;
  FileList::Reader reader(files_);
  size_t at = 0;
  do {
    Json json;
    json.open('{');
    json.key("from");
    json.value(uint32_t(at));
    json.key("total");
    json.value(uint32_t(files_.size()));
    json.key("files");
    json.open('[');
    for (; json.str().size() < PART && reader.next(file); at++) json.item(file);
    json.close(']');
    json.close('}');
    platform_.broadcast(json.str());
  } while (at < files_.size());
}

const State &Marlink::shown() {
  State &shown = shown_;
  shown = state_;
  shown.baud.rate = baudRate_;
  shown.baud.automatic = !baud_.fixed;
  auto &job = shown.job;
  if (uploading()) {
    job.status = State::Job::Status::uploading;
    job.file = request_->name;
    job.done = upload_->active() ? upload_->acknowledged() : 0;
    job.total = request_->size;
  } else if (job.status != State::Job::Status::none) {
    // Marlin says the name only once the print is on its way, after homing and heating.
    if (job.file.empty()) {
      job.file = openedFile_;
      for (FileList::Reader reader(files_); reader.next(file);)
        if (file.path == openedFile_) {
          job.file = file.name;
          break;
        }
    }
    job.elapsed = printingMs_ / 1000;
    job.speed = speed_;
    if (slicerLeftMs_)
      job.left = uint64_t(slicerLeftMs_) / 10 / (speed_ ? speed_ : 100);
    // Else guess. Too early, most of the time so far was heating, which says nothing about the rest.
    else if (job.elapsed >= 60 && job.done > job.total / 50) job.left = uint64_t(job.elapsed) * (job.total - job.done) / job.done;
  }
  return shown;
}

void Marlink::publish() {
  if (now_ - publishedAt_ < PUBLISH_MS) return;
  Json json;
  json.open('{');
  json.key("state");
  json.value(shown());
  json.close('}');
  const uint64_t hash = hashOf(json.str());
  if (hash == published_) return;
  published_ = hash;
  publishedAt_ = now_;
  platform_.broadcast(json.str());
}

void Marlink::tick(uint32_t now) {
  if (state_.job.status == State::Job::Status::printing) {
    printingMs_ += now - now_;
    // Until the slicer's next word. Never 0, which means that it is not known.
    const uint32_t passed = uint64_t(now - now_) * (speed_ ? speed_ : 100) / 100;
    if (slicerLeftMs_) slicerLeftMs_ = slicerLeftMs_ > passed + 1000 ? slicerLeftMs_ - passed : 1000;
  }
  now_ = now;
  poll();
  publish();
}

}  // namespace marlink
