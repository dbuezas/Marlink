// Runs the core in a task of its own. Everything here can be called from other tasks.
#pragma once
#include <string>

#include "../core/octoprint.hpp"
#include "../core/upload.hpp"

namespace printer {
// setup: there is no WiFi network yet, the dashboard asks for one.
void start(bool setup);

void clientConnected();
void clientMessage(std::string message);
// Answers a request of OctoPrint's API.
marlink::Response octoprint(const char *method, std::string_view path, const std::string &body);

// One upload at a time, from one task: startUpload, then freeBlock and add for the data, finishUpload, uploadResult.
// Returns the size for the blocks, or 0 if there is no upload: uploadResult() says why.
size_t startUpload(const std::string &name, uint32_t size, bool print, marlink::Packing packing);
// An empty block, or nullptr if the upload ended.
marlink::Block *freeBlock();
void add(marlink::Block *block);
void finishUpload();
void cancelUpload(const char *reason);
// Waits for the end. What went wrong, or nothing.
std::string uploadResult();
}  // namespace printer
