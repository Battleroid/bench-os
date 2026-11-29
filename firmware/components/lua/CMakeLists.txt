# Lua 5.4.7 (MIT, LICENSE.txt), unmodified sources from lua.org (sha256 9fbf5e28...cfbf1e30).
file(GLOB LUA_SRCS ${CMAKE_CURRENT_LIST_DIR}/src/*.c)
idf_component_register(SRCS ${LUA_SRCS} INCLUDE_DIRS "src")
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -Wno-unused-function -Wno-maybe-uninitialized -Wno-implicit-fallthrough)
