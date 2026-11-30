idf_component_register(SRCS "main.c" "console.c" "plat_esp.c" "sound.c" "sensors.c" "air.c" "thermal.c" "onboard.c" "camera_plat.c" "lua_plat.c" "media_plat.c" "web_plat.c" "maps_plat.c" "ble_bridge.c"
    INCLUDE_DIRS "."
    REQUIRES bt esp_hosted esp_http_server esp_http_client esp-tls mbedtls t5_core t5_bsp t5_display t5_input t5_storage t5_time t5_ui t5_audio t5_camera t5_usb t5_wifi t5_battery t5_compat t5_imu fatfs t5kbd t5desk t5fonts mlx90640 lvgl__lvgl
             console mbedtls nvs_flash esp_timer esp_driver_i2c esp_driver_tsens esp_driver_gpio esp_driver_uart esp_app_format
    WHOLE_ARCHIVE)   # the plat_* implementations are only referenced from t5desk, linked later
