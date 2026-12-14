idf_component_register(
    SRCS "main.c" "network.c" "bridge.c" "ext_io.c" "pm1003.c" "ble_music.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp32_s3_touch_rlcd_4_2b ui esp_adc esp_driver_uart esp_driver_gpio esp_driver_ledc esp_event esp_http_client
                  bt esp_netif esp_timer esp_wifi lwip nvs_flash
                  espressif__cjson esp_common esp_system esp_psram freertos heap log
)
