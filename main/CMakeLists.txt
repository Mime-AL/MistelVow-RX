idf_component_register(SRCS "broadcast.c" "settings_menu.c" "psk_ap.c" "keypad.c" "radio_channel.c" "espnow_example_main.c" "ssd1306.c" "font16x16.c" "nvs_config.c"
                    PRIV_REQUIRES nvs_flash esp_event esp_netif esp_wifi esp_driver_i2c esp_driver_gpio
                       esp_http_server esp_timer esp_hw_support mbedtls
                    INCLUDE_DIRS ".")
