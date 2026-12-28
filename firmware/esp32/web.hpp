#pragma once
#include <functional>
#include <string>

namespace web {
struct Events {
  std::function<void()> connected;
  std::function<void(std::string)> message;
};
// Both events come from the web server's task.
void start(Events events);
void broadcast(const std::string &text);
}  // namespace web
