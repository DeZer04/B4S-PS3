# find_package(SDL2) for headless builds: SDL2 2.32.10 headers plus sdl2_null.c (no devices).
if(NOT TARGET SDL2::SDL2)
    add_library(sdl2_null STATIC "${CMAKE_CURRENT_LIST_DIR}/sdl2_null.c")
    target_include_directories(sdl2_null PUBLIC "${CMAKE_CURRENT_LIST_DIR}/include")
    add_library(SDL2::SDL2 ALIAS sdl2_null)
endif()
set(SDL2_FOUND TRUE)
set(SDL2_INCLUDE_DIRS "${CMAKE_CURRENT_LIST_DIR}/include")
set(SDL2_LIBRARIES SDL2::SDL2)
