# Native apps for the microSD card (t5desk/benchapp.h). In an app's component CMakeLists.txt, after
# idf_component_register(SRCS ...) (without WHOLE_ARCHIVE: nothing of it goes into the firmware):
#
#   bench_app_elf(NAME doom ELF doom.elf FILES manifest.toml icon.png)
#
# compiles the component as position-independent code and links it into
# build/apps/NAME/ELF: a shared object whose entry is bench_app_main, importing only what the
# Bench OS SDK exports (checked: tools/bench_app_check.py). FILES are copied next to it. Copy that
# folder to the card's apps folder (/sd/apps/NAME/).
function(bench_app_elf)
    cmake_parse_arguments(A "" "NAME;ELF" "FILES" ${ARGN})
    # code that runs wherever it's loaded; no small data either (gp belongs to the firmware)
    target_compile_options(${COMPONENT_LIB} PRIVATE -fPIC -fvisibility=hidden -msmall-data-limit=0 -mno-relax
        "SHELL:-include ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/include/t5desk/benchapp_compat.h")   # errno without thread-local storage (SHELL: keeps a second -include from being deduplicated away)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE BENCH_APP_ELF)
    idf_build_get_property(build_dir BUILD_DIR)
    idf_build_get_property(python PYTHON)
    set(tools ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../../tools)
    set(out_dir ${build_dir}/apps/${A_NAME})
    set(elf ${out_dir}/${A_ELF})
    set(copies)
    foreach(f ${A_FILES})
        get_filename_component(fn ${f} NAME)
        add_custom_command(OUTPUT ${out_dir}/${fn}
            COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_LIST_DIR}/${f} ${out_dir}/${fn}
            DEPENDS ${CMAKE_CURRENT_LIST_DIR}/${f} VERBATIM)
        list(APPEND copies ${out_dir}/${fn})
    endforeach()
    add_custom_command(OUTPUT ${elf}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${out_dir}
        COMMAND ${python} ${tools}/bench_app_link.py --cc ${CMAKE_C_COMPILER} --cflags ${build_dir}/toolchain/cflags
                --out ${elf} $<TARGET_FILE:${COMPONENT_LIB}>
        COMMAND ${CMAKE_COMMAND} -E copy ${elf} ${elf}.debug       # unstripped, for addr2line (not for the card)
        COMMAND ${CMAKE_STRIP} --strip-unneeded --remove-section=.comment --remove-section=.riscv.attributes ${elf}
        COMMAND ${python} ${tools}/bench_app_check.py --nm ${CMAKE_NM} --exports ${build_dir}/bench_sdk_exports.txt ${elf}
        DEPENDS ${COMPONENT_LIB} ${tools}/bench_app_check.py ${tools}/bench_app_link.py
        COMMENT "Linking the native app ${A_NAME}/${A_ELF}"
        VERBATIM)
    add_custom_target(${A_NAME}_app ALL DEPENDS ${elf} ${copies})
    add_dependencies(${A_NAME}_app bench_sdk_exports)       # main/CMakeLists.txt: the list it's checked against
endfunction()
