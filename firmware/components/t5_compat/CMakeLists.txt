idf_component_register(SRCS "compat.c" "rail.c" INCLUDE_DIRS "include" REQUIRES t5_core t5_imu PRIV_REQUIRES t5_bsp t5_pins freertos esp_hw_support)
