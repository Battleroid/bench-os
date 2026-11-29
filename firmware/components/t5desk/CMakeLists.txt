idf_component_register(SRCS "theme.c" "wm.c" "menu.c" "widgets.c" "icons.c" "app.c" "apps/basic.c" "apps/dashboards.c" "apps/files.c" "apps/recorder.c" "apps/camera.c" "apps/luatools.c" "lua/lrt.c" "lua/lui.c" "lua/lsys.c" "lua/samples.c" "tsdb.c" "pchart.c" "rec.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl t5fonts lua)

# Labels are truncated on purpose to fit their space; menu and item tables leave trailing
# fields (icon, check, submenu) zero on purpose.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation -Wno-missing-field-initializers)
