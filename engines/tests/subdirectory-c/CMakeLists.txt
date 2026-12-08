# Projet hôte en C seul qui ajoute engines/ par add_subdirectory.
cmake_minimum_required(VERSION 3.16)
project(sandboxer_host_subdirectory_c LANGUAGES C)
add_subdirectory(../.. engines EXCLUDE_FROM_ALL)
add_executable(host ../c/main.c)
target_link_libraries(host PRIVATE sandboxer::principal)
enable_testing()
add_test(NAME host COMMAND host)
