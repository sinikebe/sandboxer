# Un client C extérieur par moteur du paquet installé : il obtient le moteur et
# appelle sbx_thread_count() et sbx_set_thread_count().
cmake_minimum_required(VERSION 3.16)
project(sandboxer_host_threads LANGUAGES C)
find_package(sandboxer CONFIG REQUIRED)
enable_testing()
foreach(nom ${sandboxer_ENGINES})
  add_executable(threads-${nom} main.c)
  target_compile_definitions(threads-${nom} PRIVATE SBX_EXAMPLE_ENGINE=${nom})
  target_link_libraries(threads-${nom} PRIVATE sandboxer::${nom})
  add_test(NAME threads-${nom} COMMAND threads-${nom})
endforeach()
