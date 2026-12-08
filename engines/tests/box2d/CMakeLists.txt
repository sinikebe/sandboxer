# Jeu qui a son propre Box2D et lie les trois moteurs qui embarquent LiquidFun.
cmake_minimum_required(VERSION 3.16)
project(sandboxer_host_box2d LANGUAGES CXX)
find_package(sandboxer CONFIG REQUIRED)
add_executable(game game.cpp)
target_link_libraries(game PRIVATE sandboxer::liquidfun sandboxer::cfd_dem sandboxer::gic)
enable_testing()
add_test(NAME game COMMAND game)
