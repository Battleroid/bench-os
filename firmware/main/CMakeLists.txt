idf_component_register(SRCS "main.c" "console.c" "plat_esp.c" "sound.c" "sensors.c" "air.c" "thermal.c" "onboard.c" "camera_plat.c" "lua_plat.c" "media_plat.c" "web_plat.c" "maps_plat.c" "ble_bridge.c" "elfapp_plat.c"
    INCLUDE_DIRS "."
    REQUIRES bt esp_hosted esp_http_server esp_http_client esp-tls mbedtls t5_core t5_bsp t5_display t5_input t5_storage t5_time t5_ui t5_audio t5_camera t5_usb t5_wifi t5_battery t5_compat t5_imu fatfs t5kbd t5desk t5fonts mlx90640 lvgl__lvgl
             console mbedtls nvs_flash esp_timer esp_driver_i2c esp_driver_tsens esp_driver_gpio esp_driver_uart esp_app_format espressif__elf_loader esp_mm
    WHOLE_ARCHIVE)   # the plat_* implementations are only referenced from t5desk, linked later
# apps from the card run from an executable mapping of PSRAM (elfapp_plat.c): the loader's allocator goes through ours
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_elf_malloc" "-Wl,--wrap=esp_elf_free")

# The app SDK's symbol table (tools/gen_sdk_syms.py), made after the libraries it lists are built:
# everything they define, plus main/sdk_exports.txt. build/bench_sdk_exports.txt is what app builds
# check their imports against.
set(sdk_libs)
foreach(c t5desk lvgl__lvgl t5fonts t5_ui t5_core t5_audio)
    idf_component_get_property(lib ${c} COMPONENT_LIB)
    list(APPEND sdk_libs $<TARGET_FILE:${lib}>)
    list(APPEND sdk_deps ${lib})
endforeach()
idf_build_get_property(build_dir BUILD_DIR)
idf_build_get_property(python PYTHON)
set(sdk_s ${CMAKE_CURRENT_BINARY_DIR}/sdk_syms.S)
add_custom_command(OUTPUT ${sdk_s} ${build_dir}/bench_sdk_exports.txt
    COMMAND ${python} ${CMAKE_CURRENT_LIST_DIR}/../../tools/gen_sdk_syms.py --nm ${CMAKE_NM} --out ${sdk_s}
            --list ${build_dir}/bench_sdk_exports.txt --extra ${CMAKE_CURRENT_LIST_DIR}/sdk_exports.txt
            --header ${CMAKE_CURRENT_LIST_DIR}/../components/t5desk/include/t5desk/plat.h ${sdk_libs}
    DEPENDS ${sdk_deps} ${CMAKE_CURRENT_LIST_DIR}/sdk_exports.txt ${CMAKE_CURRENT_LIST_DIR}/../components/t5desk/include/t5desk/plat.h ${CMAKE_CURRENT_LIST_DIR}/../../tools/gen_sdk_syms.py
    VERBATIM)
set_source_files_properties(${sdk_s} PROPERTIES GENERATED TRUE)
target_sources(${COMPONENT_LIB} PRIVATE ${sdk_s})
add_custom_target(bench_sdk_exports DEPENDS ${sdk_s})     # what native app builds wait for (bench_app_elf)
