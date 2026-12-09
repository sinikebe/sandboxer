# Jeu qui a son propre Box2D et ajoute engines/ par add_subdirectory.
cmake_minimum_required(VERSION 3.16)
project(sandboxer_host_subdirectory_box2d LANGUAGES CXX)
set(SBX_EXAMPLES OFF CACHE BOOL "")
add_subdirectory(../.. engines EXCLUDE_FROM_ALL)
add_executable(game ../box2d/game.cpp)
target_link_libraries(game PRIVATE sandboxer::liquidfun sandboxer::cfd_dem sandboxer::gic)
enable_testing()
add_test(NAME game COMMAND game)
