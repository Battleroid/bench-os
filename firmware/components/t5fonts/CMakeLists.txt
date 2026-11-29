# Desktop fonts baked by tools/bake_fonts.py. open/ holds the committed set (Archivo + Obel Mono,
# OFL). If local/ exists (fonts you supplied in design/fonts/local/, never committed), it wins.
if(EXISTS ${CMAKE_CURRENT_LIST_DIR}/local/include/t5fonts.h)
    set(T5F_DIR local)
else()
    set(T5F_DIR open)
endif()
file(GLOB T5F_SRCS ${CMAKE_CURRENT_LIST_DIR}/${T5F_DIR}/*.c)
idf_component_register(SRCS ${T5F_SRCS} INCLUDE_DIRS "${T5F_DIR}/include" REQUIRES lvgl__lvgl)
