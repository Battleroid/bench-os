cmake_minimum_required(VERSION 3.22)
set(SDKCONFIG_DEFAULTS "sdkconfig.board;sdkconfig.defaults")
# Optional apps (github.com/Battleroid/bench-os-apps), kept apart because their licences differ:
# set BENCH_OS_APPS to a checkout and each app folder in it is built in. Use its own build folder,
# e.g.  idf.py -B build-apps build. Without it, nothing changes.
if(DEFINED ENV{BENCH_OS_APPS})
    file(GLOB bench_apps LIST_DIRECTORIES true "$ENV{BENCH_OS_APPS}/*")
    foreach(dir ${bench_apps})
        if(IS_DIRECTORY ${dir} AND EXISTS ${dir}/CMakeLists.txt)
            list(APPEND EXTRA_COMPONENT_DIRS ${dir})
            message(STATUS "Bench OS optional app: ${dir}")
        endif()
    endforeach()
endif()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
set(PROJECT_VER "0.0.1")
project(tab5desk)
# LVGL's renderer and the display pipeline keep -O2 under the size-first default.
foreach(hot lvgl__lvgl t5_ui)
    idf_component_get_property(hot_lib ${hot} COMPONENT_LIB)
    target_compile_options(${hot_lib} PRIVATE -O2)
endforeach()
