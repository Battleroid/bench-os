idf_component_register(
    SRCS "wifi.c" "hosted_compat.c"
    INCLUDE_DIRS "include"
    REQUIRES t5_core
    PRIV_REQUIRES t5_bsp t5_pins t5_storage t5_time esp_wifi esp_netif esp_event nvs_flash espressif__esp_hosted esp_mm heap
)
# esp_hosted against the factory C6 firmware, and Wi-Fi buffers in PSRAM (hosted_compat.c).
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=eh_host_bus_sdio_set_rx_staging_target"
                      "-u __wrap_eh_host_bus_sdio_set_rx_staging_target"
                      "-Wl,--wrap=eh_host_port_dma_alloc" "-u __wrap_eh_host_port_dma_alloc"
                      "-Wl,--wrap=esp_wifi_remote_channel_rx" "-u __wrap_esp_wifi_remote_channel_rx")
