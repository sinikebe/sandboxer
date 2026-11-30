cmake_minimum_required(VERSION 3.22)
project(SandboxerAndroid LANGUAGES C CXX)

set(implementations "${CMAKE_CURRENT_SOURCE_DIR}/../../../../..")
set(variants cpp-sdl2 vases-communicants margolus-etat)
if(SIMULATION STREQUAL "collection")
    set(selected_variants ${variants})
elseif(SIMULATION IN_LIST variants)
    set(selected_variants "${SIMULATION}")
else()
    message(FATAL_ERROR "Simulation Android inconnue : ${SIMULATION}")
endif()

set(SDL_SHARED ON CACHE BOOL "")
set(SDL_STATIC OFF CACHE BOOL "")
set(SDL_TEST OFF CACHE BOOL "")
add_subdirectory("${SANDBOXER_SDL_DIR}" sdl EXCLUDE_FROM_ALL)

add_library(main SHARED android_main.cpp)
if(SIMULATION STREQUAL "collection")
    target_compile_definitions(main PRIVATE SANDBOXER_COLLECTION)
endif()

foreach(name IN LISTS selected_variants)
    set(variant "${implementations}/${name}")
    target_sources(main PRIVATE
        "${variant}/main.cpp"
        "${variant}/world.cpp"
        "${variant}/scene.cpp"
    )
    # Give each desktop entry its own symbol in the combined Android library.
    if(SIMULATION STREQUAL "collection")
        string(REPLACE "-" "_" symbol "${name}")
        set(entry "SandboxerMain_${symbol}")
    else()
        set(entry SandboxerMain)
    endif()
    set_source_files_properties("${variant}/main.cpp" PROPERTIES COMPILE_DEFINITIONS "main=${entry}")
endforeach()

# Standalone vases also uses the baseline world. The collection includes it above.
if(SIMULATION STREQUAL "vases-communicants")
    target_sources(main PRIVATE "${implementations}/cpp-sdl2/world.cpp")
endif()

target_compile_features(main PRIVATE cxx_std_17)
target_link_libraries(main PRIVATE SDL2::SDL2)
