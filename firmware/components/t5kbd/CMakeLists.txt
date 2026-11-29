idf_component_register(SRCS "t5kbd.c" INCLUDE_DIRS "include"
    REQUIRES t5_core
    PRIV_REQUIRES t5_bsp t5_pins t5_ui lvgl__lvgl esp_driver_gpio esp_rom freertos log)
