idf_component_register(
  SRCS "main.cpp" "acks.cpp" "blackbox.cpp" "guard.cpp" "wifi.cpp" "web.cpp" "printer.cpp" "../core/marlink.cpp" "../core/upload.cpp" "../core/text_upload.cpp" "../core/octoprint.cpp"
  INCLUDE_DIRS "."
  REQUIRES esp_driver_uart esp_driver_spi esp_driver_gpio esp_http_server esp_wifi esp_netif esp_event esp_timer nvs_flash app_update mdns
)
