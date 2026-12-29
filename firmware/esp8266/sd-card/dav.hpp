// The SD card as a network drive, with WebDAV: macOS, Windows and Linux open it without any extra program.
#pragma once
#include <functional>
#include <string>

#include "../http.hpp"

namespace dav {

inline constexpr char ROOT[] = "/sd";

bool handles(const Request &request);

// put: saves the request's body as this file of about this size, and returns what went wrong. get: answers with this file.
// True: something in the main folder changed.
bool serve(Request &request, const std::function<std::string(const std::string &path, uint32_t size)> &put,
           const std::function<void(const std::string &path)> &get);

}  // namespace dav
