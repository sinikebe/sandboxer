# Moteurs de Sandboxer : une bibliothèque par moteur (issue #72).
#
#   sandboxer::api        contrat public seul (include/sandboxer/sandboxer.h)
#   sandboxer::common     code partagé par les moteurs (corps, sillage, fils)
#   sandboxer::gpu        socle GPU facultatif (moteurs pipes, grid et pbf)
#   sandboxer::<moteur>   principal, margolus, pixels, lbm, mpm, liquidfun,
#                         cfd_dem, gic, lgca, pipes, grid, pbf, multiscale
#
# Un jeu lie le moteur qu'il a choisi et appelle sbx_<moteur>_engine().
# Ce dossier se construit seul (cmake -S engines) ou par add_subdirectory.
cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(sandboxer_engines C CXX)
  set(SBX_ENGINES_SEULS ON)
  if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
  endif()
else()
  set(SBX_ENGINES_SEULS OFF)
  # Projet hôte en C++ seul ou en C seul : les moteurs ont des sources dans
  # les deux langages (common/threads.c, lbm/lbm.c).
  get_property(sbx_langages GLOBAL PROPERTY ENABLED_LANGUAGES)
  if(NOT "CXX" IN_LIST sbx_langages)
    # Hôte en C seul : ses programmes sont liés par le compilateur C, à qui il
    # faut donner la bibliothèque standard du C++ (voir sandboxer_common).
    set(SBX_HOTE_SANS_CXX ON)
  endif()
  enable_language(C)
  enable_language(CXX)
endif()
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

option(SBX_OPENMP "Fils de calcul OpenMP si disponibles" ON)
option(SBX_SHARED "Construire chaque moteur en bibliothèque partagée" OFF)
option(SBX_EXAMPLES "Construire l'exemple minimal de chaque moteur" ${SBX_ENGINES_SEULS})

set(SBX_ENGINES principal margolus pixels lbm mpm liquidfun cfd_dem gic lgca pipes grid pbf multiscale
    CACHE INTERNAL "Moteurs disponibles")

# ---- Contrat public ----
add_library(sandboxer_api INTERFACE)
add_library(sandboxer::api ALIAS sandboxer_api)
target_include_directories(sandboxer_api INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)
if(SBX_SHARED)
  target_compile_definitions(sandboxer_api INTERFACE $<INSTALL_INTERFACE:SBX_USING_SHARED>)
endif()

# Options de compilation communes à tout le code des moteurs.
function(sbx_options cible)
  if(MSVC)
    target_compile_options(${cible} PRIVATE /O2)
  else()
    target_compile_options(${cible} PRIVATE -O3 -Wall -Wno-unknown-pragmas -Wno-unused-function)
  endif()
  if(EMSCRIPTEN)
    target_compile_options(${cible} PRIVATE -fexceptions)
    target_link_options(${cible} INTERFACE -fexceptions)
  endif()
  # Code indépendant de la position, y compris dans les archives statiques :
  # un jeu peut les lier dans un module partagé (extension Godot, greffon).
  # -fno-semantic-interposition garde le code des moteurs tel qu'il est sans PIC.
  set_target_properties(${cible} PROPERTIES POSITION_INDEPENDENT_CODE ON)
  if(NOT MSVC AND NOT EMSCRIPTEN)
    include(CheckCXXCompilerFlag)
    check_cxx_compiler_flag(-fno-semantic-interposition SBX_SANS_INTERPOSITION)
    if(SBX_SANS_INTERPOSITION)
      target_compile_options(${cible} PRIVATE -fno-semantic-interposition)
    endif()
  endif()
  sbx_masquer(${cible})
  if(SBX_SHARED)
    target_compile_definitions(${cible} PRIVATE SBX_BUILDING_SHARED)
  endif()
endfunction()
# Seuls les symboles marqués SBX_API sortent d'une bibliothèque partagée, que
# ce soit celle d'un moteur ou le module d'un jeu qui embarque une archive.
# Avec le code indépendant de la position, cela garde aussi les appels et les
# accès directs à l'intérieur d'un moteur.
function(sbx_masquer cible)
  set_target_properties(${cible} PROPERTIES
                        C_VISIBILITY_PRESET hidden CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
endfunction()

# ---- Code partagé (toujours statique : chaque moteur l'embarque) ----
add_library(sandboxer_common STATIC common/volumes_cellules.cpp common/threads.c)
add_library(sandboxer::common ALIAS sandboxer_common)
target_link_libraries(sandboxer_common PUBLIC sandboxer_api)
# En-têtes internes : visibles des moteurs et de l'application de test du
# dépôt, pas d'un paquet installé.
target_include_directories(sandboxer_common PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/common>)
sbx_options(sandboxer_common)
if(SBX_HOTE_SANS_CXX)
  foreach(lib ${CMAKE_CXX_IMPLICIT_LINK_LIBRARIES})
    if(lib MATCHES "^(stdc\\+\\+|c\\+\\+|c\\+\\+abi|supc\\+\\+|m)$")
      target_link_libraries(sandboxer_common INTERFACE $<BUILD_INTERFACE:${lib}>)
    endif()
  endforeach()
endif()
if(SBX_OPENMP AND NOT EMSCRIPTEN)
  find_package(OpenMP)
  if(ANDROID)
    # NDK : libomp liée en statique, rien à embarquer à côté.
    target_compile_options(sandboxer_common PUBLIC -fopenmp)
    target_link_options(sandboxer_common INTERFACE -fopenmp -static-openmp)
  elseif(WIN32 AND NOT MSVC AND OpenMP_CXX_FOUND)
    # FindOpenMP désigne libgomp.dll.a ; -fopenmp au lien avec -static prend libgomp.a.
    target_compile_options(sandboxer_common PUBLIC -fopenmp)
    target_link_options(sandboxer_common INTERFACE -fopenmp)
  elseif(OpenMP_C_FOUND AND OpenMP_CXX_FOUND)
    # Dans le paquet installé, sandboxer::openmp (défini par
    # sandboxer-config.cmake) apporte la bibliothèque d'exécution OpenMP avec
    # laquelle ces archives sont construites, par son nom : le compilateur du
    # jeu n'a pas à savoir compiler OpenMP, ni à être celui du paquet.
    target_link_libraries(sandboxer_common PUBLIC
        $<BUILD_INTERFACE:OpenMP::OpenMP_C> $<BUILD_INTERFACE:OpenMP::OpenMP_CXX>
        $<INSTALL_INTERFACE:sandboxer::openmp>)
    set(SBX_PAQUET_OPENMP ON)
    set(SBX_PAQUET_OPENMP_LIBS "${OpenMP_CXX_LIB_NAMES}")
  endif()
endif()

# ---- Socle GPU : OpenGL chargé à l'exécution sur Linux, Android et Windows,
# WebGL 2 sur le web. Sans carte ni pilote, les moteurs restent sur le CPU. ----
# En mode partagé le socle est lui aussi une bibliothèque partagée, pour que
# les moteurs GPU et le programme hôte aient un seul contexte et un seul
# profil des passes.
if(SBX_SHARED)
  add_library(sandboxer_gpu SHARED gpu/gpu.cpp)
else()
  add_library(sandboxer_gpu STATIC gpu/gpu.cpp)
endif()
add_library(sandboxer::gpu ALIAS sandboxer_gpu)
target_link_libraries(sandboxer_gpu PUBLIC sandboxer_common)
target_include_directories(sandboxer_gpu PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/gpu>)
sbx_options(sandboxer_gpu)
if(SBX_SHARED)
  # Son interface C++ (gpu.hpp) est appelée par les moteurs et par le banc :
  # SBX_GPU_API l'exporte de la bibliothèque et l'importe chez eux (DLL Windows).
  target_compile_definitions(sandboxer_gpu PRIVATE SBX_GPU_BUILDING_SHARED INTERFACE SBX_GPU_USING_SHARED)
endif()
if(EMSCRIPTEN)
  target_link_options(sandboxer_gpu INTERFACE -sMAX_WEBGL_VERSION=2)
elseif(WIN32)
  target_link_libraries(sandboxer_gpu PUBLIC opengl32 gdi32 user32)
else()
  target_link_libraries(sandboxer_gpu PUBLIC ${CMAKE_DL_LIBS})
endif()

# LiquidFun 1.1.0 : sources portables figées (aussi le Box2D des grains rigides), y compris pour Android et le web hors ligne.
set(SBX_LIQUIDFUN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/liquidfun")
file(GLOB_RECURSE SBX_LIQUIDFUN_SOURCES CONFIGURE_DEPENDS "${SBX_LIQUIDFUN_DIR}/Box2D/*.cpp")
add_library(sbx_liquidfun STATIC ${SBX_LIQUIDFUN_SOURCES})
set_target_properties(sbx_liquidfun PROPERTIES POSITION_INDEPENDENT_CODE ON)
# Box2D reste privé : un jeu qui embarque son propre Box2D ne doit pas voir celui-ci.
sbx_masquer(sbx_liquidfun)
# La visibilité cachée ne suffit pas pour une archive statique liée dans le même
# programme qu'un autre Box2D : tous les noms globaux du fournisseur reçoivent le
# préfixe sbx_ (sbx_prefix.h, généré par prefix.py), dans ses sources et dans
# les moteurs qui l'utilisent.
if(MSVC)
  target_compile_options(sbx_liquidfun PUBLIC "$<BUILD_INTERFACE:/FI${SBX_LIQUIDFUN_DIR}/sbx_prefix.h>")
else()
  target_compile_options(sbx_liquidfun PUBLIC "$<BUILD_INTERFACE:SHELL:-include \"${SBX_LIQUIDFUN_DIR}/sbx_prefix.h\">")
endif()
target_include_directories(sbx_liquidfun SYSTEM PUBLIC $<BUILD_INTERFACE:${SBX_LIQUIDFUN_DIR}>)

# ---- Un moteur = une bibliothèque ----
# sbx_engine(<nom> SOURCES <fichiers> [LIBS <cibles>])
function(sbx_engine nom)
  cmake_parse_arguments(M "" "" "SOURCES;LIBS" ${ARGN})
  if(SBX_SHARED)
    # sbx_thread_count() et sbx_set_thread_count() font partie du contrat :
    # chaque bibliothèque partagée de moteur les exporte elle-même.
    add_library(sandboxer_${nom} SHARED ${M_SOURCES} common/threads.c)
  else()
    add_library(sandboxer_${nom} STATIC ${M_SOURCES})
  endif()
  add_library(sandboxer::${nom} ALIAS sandboxer_${nom})
  # Les bibliothèques propres au moteur (Box2D embarqué, socle GPU) restent
  # privées : leurs options de compilation, dont le préfixage des noms de
  # Box2D, ne doivent pas atteindre les sources du jeu.
  target_link_libraries(sandboxer_${nom} PUBLIC sandboxer_common PRIVATE ${M_LIBS})
  sbx_options(sandboxer_${nom})
  if(SBX_SHARED AND UNIX AND NOT APPLE)
    # Les moteurs GPU retrouvent libsandboxer_gpu.so à côté d'eux.
    set_target_properties(sandboxer_${nom} PROPERTIES INSTALL_RPATH "\$ORIGIN")
  endif()
endfunction()

sbx_engine(principal SOURCES principal/principal.cpp principal/contract.cpp)
sbx_engine(margolus SOURCES margolus/margolus.cpp margolus/contract.cpp)
target_include_directories(sandboxer_margolus PRIVATE margolus)
sbx_engine(pixels SOURCES pixels/pixels.cpp pixels/contract.cpp pixels/cpp-sdl2/world.cpp pixels/vases-communicants/world.cpp)
target_include_directories(sandboxer_pixels PRIVATE pixels)
sbx_engine(lbm SOURCES lbm/lbm.c lbm/contract.cpp)
target_include_directories(sandboxer_lbm PRIVATE lbm)
if(NOT MSVC)
  # Sans ces deux options le noyau de calcul de LBM n'est pas vectorisé (voir lbm.h).
  set_source_files_properties(lbm/lbm.c PROPERTIES COMPILE_OPTIONS "-fno-math-errno;-fno-trapping-math")
endif()
sbx_engine(mpm SOURCES mpm/mpm.cpp mpm/contract.cpp)
sbx_engine(cfd_dem SOURCES cfd-dem/cfd_dem.cpp cfd-dem/contract.cpp LIBS sbx_liquidfun)
sbx_engine(gic SOURCES gic/gic.cpp gic/contract.cpp LIBS sbx_liquidfun)
sbx_engine(lgca SOURCES lgca/lgca.cpp lgca/contract.cpp)

sbx_engine(liquidfun SOURCES liquidfun/liquidfun.cpp liquidfun/contract.cpp LIBS sbx_liquidfun)

sbx_engine(pipes SOURCES pipes/pipes.cpp pipes/contract.cpp LIBS sandboxer_gpu)
target_include_directories(sandboxer_pipes PRIVATE pipes)
sbx_engine(grid SOURCES grid/grid.cpp grid/contract.cpp LIBS sandboxer_gpu)
target_include_directories(sandboxer_grid PRIVATE grid)
sbx_engine(pbf SOURCES pbf/pbf.cpp pbf/contract.cpp LIBS sandboxer_gpu)
target_include_directories(sandboxer_pbf PRIVATE pbf)
sbx_engine(multiscale SOURCES multiscale/multiscale.cpp multiscale/contract.cpp)

# ---- Exemple minimal : un programme C par moteur, lié à ce seul moteur ----
if(SBX_EXAMPLES)
  enable_testing()
  foreach(nom ${SBX_ENGINES})
    add_executable(example-${nom} examples/minimal.c)
    target_compile_definitions(example-${nom} PRIVATE SBX_EXAMPLE_ENGINE=${nom})
    target_link_libraries(example-${nom} PRIVATE sandboxer::${nom})
    add_test(NAME example-${nom} COMMAND example-${nom})
  endforeach()
endif()

# ---- Installation : en-têtes publics et bibliothèques ----
include(GNUInstallDirs)
install(DIRECTORY include/sandboxer DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
set(cibles sandboxer_api sandboxer_common sandboxer_gpu sbx_liquidfun)
foreach(nom ${SBX_ENGINES})
  list(APPEND cibles sandboxer_${nom})
endforeach()
# Noms des cibles dans le paquet installé : sandboxer::principal, sandboxer::api...
set_target_properties(sandboxer_api PROPERTIES EXPORT_NAME api)
set_target_properties(sandboxer_common PROPERTIES EXPORT_NAME common)
set_target_properties(sandboxer_gpu PROPERTIES EXPORT_NAME gpu)
set_target_properties(sbx_liquidfun PROPERTIES EXPORT_NAME liquidfun_vendor)
foreach(nom ${SBX_ENGINES})
  set_target_properties(sandboxer_${nom} PROPERTIES EXPORT_NAME ${nom})
endforeach()
install(TARGETS ${cibles} EXPORT sandboxer
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(EXPORT sandboxer NAMESPACE sandboxer:: FILE sandboxer-targets.cmake
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/sandboxer)
# find_package(sandboxer) : retrouve OpenMP quand les bibliothèques en dépendent.
if(NOT SBX_PAQUET_OPENMP)
  set(SBX_PAQUET_OPENMP OFF)
endif()
set(SBX_PAQUET_STATIQUE ON)
if(SBX_SHARED)
  set(SBX_PAQUET_STATIQUE OFF)
endif()
string(REPLACE ";" " " SBX_PAQUET_MOTEURS "${SBX_ENGINES}")
configure_file(sandboxer-config.cmake.in ${CMAKE_CURRENT_BINARY_DIR}/sandboxer-config.cmake @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/sandboxer-config.cmake
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/sandboxer)
install(DIRECTORY examples DESTINATION ${CMAKE_INSTALL_DATADIR}/sandboxer)
# Licences : celle de Sandboxer (MIT) et celle de LiquidFun (zlib).
install(FILES ../LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/sandboxer)
install(FILES third_party/liquidfun/LICENSE.txt third_party/liquidfun/NOTICE
        DESTINATION ${CMAKE_INSTALL_DATADIR}/sandboxer/third_party/liquidfun)
