#pragma once
#include <string>
#include <string_view>

namespace wifi {
// Joins the saved network, or opens its own one when none is saved. True: it opened its own (first setup).
bool start();
// Others can reach this device: it has an address in the network, or its own network is open.
bool online();
// Made from the MAC address, in the form of a UUID.
std::string deviceId();
// Saves the network and restarts.
void configure(std::string_view name, std::string_view password);
}  // namespace wifi
