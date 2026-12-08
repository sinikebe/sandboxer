# Projet hôte en C seul qui ajoute engines/ par add_subdirectory : un programme
# C par moteur (l'exemple minimal), lié à ce seul moteur.
cmake_minimum_required(VERSION 3.16)
project(sandboxer_host_subdirectory_c LANGUAGES C)
set(SBX_EXAMPLES OFF CACHE BOOL "")
add_subdirectory(../.. engines EXCLUDE_FROM_ALL)
enable_testing()
foreach(nom ${SBX_ENGINES})
  add_executable(host-${nom} ../../examples/minimal.c)
  target_compile_definitions(host-${nom} PRIVATE SBX_EXAMPLE_ENGINE=${nom})
  target_link_libraries(host-${nom} PRIVATE sandboxer::${nom})
  add_test(NAME host-${nom} COMMAND host-${nom})
endforeach()
