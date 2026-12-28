#pragma once
#include <string>

namespace web {
void start();
// To every open dashboard, from any task.
void broadcast(const std::string &text);
}  // namespace web
