# Melexis MLX90640 driver (Apache-2.0), vendored unmodified from github.com/melexis/mlx90640-library
# at f6be7ca1d4a55146b705f3d347f84b773b29cc86. The I2C functions it calls (MLX90640_I2C_Driver.h)
# are provided by main/thermal.c on the backpack bus.
idf_component_register(SRCS "src/MLX90640_API.c" INCLUDE_DIRS "include")
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-unused-variable -Wno-unused-but-set-variable -Wno-maybe-uninitialized)
