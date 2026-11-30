idf_component_register(SRCS "theme.c" "wm.c" "menu.c" "widgets.c" "icons.c" "app.c" "apps/basic.c" "apps/dashboards.c" "apps/files.c" "apps/recorder.c" "apps/camera.c" "apps/mesh.c" "apps/media.c" "apps/suite.c" "apps/calc.c" "apps/sticky.c" "apps/clock.c" "apps/calendar.c" "apps/puzzle.c" "apps/keyview.c" "apps/picture.c" "apps/find.c" "apps/graph.c" "apps/thermal.c" "picio.c" "sensorfile.c" "opendlg.c" "apps/air.c" "apps/motion.c" "apps/meter.c" "apps/web.c" "apps/mapdl.c" "apps/luatools.c" "apps/native.c" "apps/cardsetup.c" "lua/lrt.c" "lua/lui.c" "lua/lsys.c" "lua/samples.c" "tsdb.c" "pchart.c" "gif.c" "alerts.c" "rec.c" "mesh/pb.c" "mesh/mesh.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl t5fonts lua)

# Labels are truncated on purpose to fit their space; menu and item tables leave trailing
# fields (icon, check, submenu) zero on purpose.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation -Wno-missing-field-initializers)
