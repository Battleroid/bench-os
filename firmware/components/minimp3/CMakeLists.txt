# minimp3 (github.com/lieff/minimp3 at 48e3a085f0e1a99446b34614e1e7f17f09dc2e82, CC0 1.0), unmodified.
idf_component_register(SRCS "minimp3.c" INCLUDE_DIRS ".")
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -Wno-unused-function -Wno-sign-compare -Wno-maybe-uninitialized)
