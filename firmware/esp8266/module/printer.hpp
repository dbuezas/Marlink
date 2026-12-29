// The printer behind the serial port, with the core that knows Marlin.
#pragma once
#include <functional>
#include <string>

#include "../../core/octoprint.hpp"
#include "../../core/upload.hpp"

namespace printer {
void start(bool setup);
// Passes on what Marlin says, and lets the core work. To call again and again.
void run();

void clientConnected();
void clientMessage(std::string_view message);
marlink::Response octoprint(std::string_view method, std::string_view path, std::string_view body);

// Passes a file on to the printer. read: 0 at its end, negative when the connection is lost. wait: called while the printer
// is busy, and has to call run(). print: may change until the end of the file. Returns what went wrong, or nothing.
std::string upload(const std::string &name, uint32_t size, const bool &print, const std::function<int(char *to, size_t size)> &read,
                   void (*wait)());
bool uploading();
}  // namespace printer
