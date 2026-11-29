idf_component_register(SRCS "main.c" "desk.c" "console.c"
    INCLUDE_DIRS "."
    REQUIRES t5_core t5_bsp t5_display t5_input t5_storage t5_ui t5kbd t5fonts lvgl__lvgl console mbedtls)
