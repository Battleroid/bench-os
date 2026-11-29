idf_component_register(SRCS "main.c" "console.c" "plat_esp.c" "sound.c"
    INCLUDE_DIRS "."
    REQUIRES t5_core t5_bsp t5_display t5_input t5_storage t5_time t5_ui t5_audio t5kbd t5desk t5fonts lvgl__lvgl
             console mbedtls nvs_flash esp_timer)
