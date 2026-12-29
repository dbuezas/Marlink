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
// While its own network is open: the networks in reach, as JSON for the page. Empty: it is not.
const std::string &networks();
// Joins the network and saves it if that works, and restarts in any case: with a wrong password its own network is back.
void configure(std::string_view name, std::string_view password);
}  // namespace wifi
