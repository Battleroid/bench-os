include(${CMAKE_CURRENT_LIST_DIR}/portable.cmake)
# From tab5os (commit d1d709b); Bench OS: t5_power and t5_imu come from t5_compat.
idf_component_register(
    SRCS ${T5_BATTERY_PORTABLE_SRCS} "battery_hw.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    REQUIRES t5_core
    PRIV_REQUIRES t5_i2c t5_pins t5_bsp t5_compat t5_storage t5_time
                  esp_driver_tsens esp_driver_usb_serial_jtag
)
