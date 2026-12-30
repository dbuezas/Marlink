// Keeps Marlink reachable: a firmware that cannot be updated over WiFi any more would need a cable.
#pragma once
#include <string_view>

namespace guard {
// First thing at the start. Goes back to the previous firmware if this one keeps crashing.
void start();
// A browser or program got an answer from the web server.
void served();
// This firmware is not confirmed yet.
bool onTrial();
// Give up now: back to the previous firmware if this one is on trial, else a restart.
[[noreturn]] void giveUp(std::string_view why);
}  // namespace guard
