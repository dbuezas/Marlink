// Marlink on an ESP32.
#include "blackbox.hpp"
#include "guard.hpp"
#include "printer.hpp"
#include "web.hpp"
#include "wifi.hpp"

extern "C" void app_main() {
  blackbox::start();
  guard::start();
  const bool setup = wifi::start();
  printer::start(setup);
  web::start();
}
