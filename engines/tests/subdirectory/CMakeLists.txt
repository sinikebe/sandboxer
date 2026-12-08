# Projet hôte en C++ seul qui ajoute engines/ par add_subdirectory.
cmake_minimum_required(VERSION 3.16)
project(sandboxer_host_subdirectory LANGUAGES CXX)
add_subdirectory(../.. engines)
add_executable(host ../cxx/main.cpp)
target_link_libraries(host PRIVATE sandboxer::principal)
enable_testing()
add_test(NAME host COMMAND host)
