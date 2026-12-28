idf_component_register(
  SRCS "main.cpp" "guard.cpp" "wifi.cpp" "web.cpp" "../core/marlink.cpp"
  INCLUDE_DIRS "."
  REQUIRES esp_driver_uart esp_http_server esp_wifi esp_netif esp_event esp_timer nvs_flash app_update mdns
)
