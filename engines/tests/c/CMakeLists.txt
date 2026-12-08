# Projet hôte en C seul, construit contre le paquet installé.
cmake_minimum_required(VERSION 3.16)
project(sandboxer_host_c LANGUAGES C)
find_package(sandboxer CONFIG REQUIRED)
add_executable(host main.c)
target_link_libraries(host PRIVATE sandboxer::principal)
enable_testing()
add_test(NAME host COMMAND host)
