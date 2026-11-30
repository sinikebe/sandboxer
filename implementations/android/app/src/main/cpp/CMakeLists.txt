cmake_minimum_required(VERSION 3.22)
project(SandboxerAndroid LANGUAGES C CXX)

set(implementations "${CMAKE_CURRENT_SOURCE_DIR}/../../../../..")
set(variants cpp-sdl2 vases-communicants margolus-etat)
if(NOT SIMULATION IN_LIST variants)
    message(FATAL_ERROR "Simulation Android inconnue : ${SIMULATION}")
endif()

set(SDL_SHARED ON CACHE BOOL "")
set(SDL_STATIC OFF CACHE BOOL "")
set(SDL_TEST OFF CACHE BOOL "")
add_subdirectory("${SANDBOXER_SDL_DIR}" sdl EXCLUDE_FROM_ALL)

set(variant "${implementations}/${SIMULATION}")
add_library(main SHARED
    android_main.cpp
    "${variant}/main.cpp"
    "${variant}/world.cpp"
    "${variant}/scene.cpp"
)
if(SIMULATION STREQUAL "vases-communicants")
    target_sources(main PRIVATE "${implementations}/cpp-sdl2/world.cpp")
endif()

# SDLActivity loads libmain and looks up SDL_main. Only the Android build
# renames the desktop entry so that the bridge can call it.
set_source_files_properties("${variant}/main.cpp" PROPERTIES COMPILE_DEFINITIONS "main=SandboxerMain")
target_compile_features(main PRIVATE cxx_std_17)
target_link_libraries(main PRIVATE SDL2::SDL2)
