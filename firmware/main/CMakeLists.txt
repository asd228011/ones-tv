set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

idf_component_register(
    SRCS "main.c" "panel.c" "tv.c" "audio.c" "ui.c" "keys.c" "provision.c" "clock.c"
         "weather.c" "radio.c" "diag.c"
         "radio_cpp.cpp" "radio_player.cc" "n32_audio_port.cc"
    INCLUDE_DIRS "."
    REQUIRES
        esp_lcd
        esp_wifi
        esp_http_server
        esp_http_client
        esp-tls
        mbedtls
        nvs_flash
        esp_netif
        esp_event
        esp_driver_gpio
        esp_driver_spi
        esp_driver_ledc
        esp_driver_uart
        esp_timer
        esp_rom
        esp_audio_codec
)
