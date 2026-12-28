#pragma once
#include <string_view>

namespace wifi {
// Joins the saved network, or opens its own one when none is saved. True: it opened its own (first setup).
bool start();
// Saves the network and restarts.
void configure(std::string_view name, std::string_view password);
}  // namespace wifi
