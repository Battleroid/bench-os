idf_component_register(SRCS "theme.c" "wm.c" "icons.c" "app.c" "apps/basic.c" "apps/dashboards.c" "tsdb.c" "pchart.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl t5fonts)

# Labels are truncated on purpose to fit their space.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation)
