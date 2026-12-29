// The last lines between Marlink and the printer, and why Marlink restarted. They are in memory that keeps its contents
// during a restart, but not without power, so a crash or a return to the previous firmware can be explained afterwards.
#pragma once
#include <string>
#include <string_view>

namespace blackbox {
// Before anything else writes a line.
void start();
void add(std::string_view line);
// What it knows about the time before this start.
std::string before();
}  // namespace blackbox
