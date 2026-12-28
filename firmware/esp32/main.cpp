// Marlink on an ESP32.
#include "guard.hpp"
#include "printer.hpp"
#include "web.hpp"
#include "wifi.hpp"

extern "C" void app_main() {
  guard::start();
  const bool setup = wifi::start();
  printer::start(setup);
  web::start();
}
