cmake_minimum_required(VERSION 3.16)
project(sandboxer C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(SBX_OPENMP "Fils de calcul OpenMP si disponibles" ON)
option(SBX_COQUILLE "Construire la coquille SDL2" ON)
option(SBX_SDL_STATIQUE "Lier SDL2 en statique (Windows)" OFF)

# ---- Version : fournie par l'intégration continue, sinon lue dans git ----
set(SBX_BUILD "" CACHE STRING "Numéro de build")
set(SBX_BRANCHE "" CACHE STRING "Branche compilée")
set(SBX_COMMIT "" CACHE STRING "Commit compilé")
set(SBX_PLATEFORME "${CMAKE_SYSTEM_NAME}" CACHE STRING "Plateforme")
find_package(Git QUIET)
if(GIT_FOUND)
  if(NOT SBX_COMMIT)
    execute_process(COMMAND ${GIT_EXECUTABLE} rev-parse --short=7 HEAD WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
                    OUTPUT_VARIABLE SBX_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  endif()
  if(NOT SBX_BRANCHE)
    execute_process(COMMAND ${GIT_EXECUTABLE} rev-parse --abbrev-ref HEAD WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
                    OUTPUT_VARIABLE SBX_BRANCHE OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  endif()
endif()
if(NOT SBX_BUILD)
  set(SBX_BUILD "local")
endif()
set(SBX_DEPOT "sinikebe/sandboxer" CACHE STRING "Dépôt GitHub des releases")
configure_file(moteurs/version.h.in ${CMAKE_BINARY_DIR}/genere/version.h @ONLY)

# ---- Historique des commits intégré au binaire (écran « À propos ») ----
set(SBX_HISTORIQUE "" CACHE FILEPATH "historique.tsv à intégrer (sinon calculé avec git)")
set(fichier_historique "${SBX_HISTORIQUE}")
find_package(Python3 COMPONENTS Interpreter QUIET)
if(NOT fichier_historique AND Python3_FOUND AND GIT_FOUND)
  execute_process(
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/outils/publication.py historique "${SBX_BRANCHE}" "${SBX_BUILD}"
            ${CMAKE_BINARY_DIR}/genere/historique.json ${CMAKE_BINARY_DIR}/genere/notes.md
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR} RESULT_VARIABLE res ERROR_QUIET OUTPUT_QUIET)
  execute_process(
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/outils/publication.py historique-texte
            ${CMAKE_BINARY_DIR}/genere/historique.json ${CMAKE_BINARY_DIR}/genere/historique.tsv
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR} RESULT_VARIABLE res2 ERROR_QUIET OUTPUT_QUIET)
  if(res EQUAL 0 AND res2 EQUAL 0)
    set(fichier_historique ${CMAKE_BINARY_DIR}/genere/historique.tsv)
  endif()
endif()
set(SBX_HISTORIQUE_OCTETS "0")
if(fichier_historique AND EXISTS "${fichier_historique}")
  file(READ "${fichier_historique}" hex HEX)
  string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," SBX_HISTORIQUE_OCTETS "${hex}")
  string(APPEND SBX_HISTORIQUE_OCTETS "0")
endif()
configure_file(moteurs/historique.c.in ${CMAKE_BINARY_DIR}/genere/historique.c @ONLY)

# ---- Moteurs : une bibliothèque par moteur, dans engines/ (issue #72) ----
add_subdirectory(../engines ${CMAKE_BINARY_DIR}/engines)

# ---- Registre des moteurs livrés (moteurs.cmake) ----
include(moteurs.cmake)
set(SBX_INCLUSIONS "")
set(SBX_REMPLISSAGE "")
set(SBX_TABLE "")
set(SBX_BIBLIOTHEQUES "")
list(LENGTH SBX_MOTEURS SBX_NOMBRE)
set(i 0)
foreach(nom ${SBX_MOTEURS})
  list(APPEND SBX_BIBLIOTHEQUES sandboxer::${nom})
  string(APPEND SBX_INCLUSIONS "#include <sandboxer/${nom}.h>\n")
  string(APPEND SBX_REMPLISSAGE "        ok &= sbx::Adaptateur<&sbx_${nom}_engine>::remplir(tables[i++]);\n")
  string(APPEND SBX_TABLE "    &tables[${i}],\n")
  math(EXPR i "${i} + 1")
endforeach()
configure_file(moteurs/registre.cpp.in ${CMAKE_BINARY_DIR}/genere/registre.cpp @ONLY)

# Ce qui appartient à l'application : registre, scènes, personnages,
# configurations et banc de mesure. Les moteurs viennent de engines/.
add_library(sbx_moteurs STATIC
    moteurs/personnages.cpp moteurs/scenes.cpp moteurs/configuration.cpp moteurs/banc.cpp
    ${CMAKE_BINARY_DIR}/genere/registre.cpp ${CMAKE_BINARY_DIR}/genere/historique.c)
target_link_libraries(sbx_moteurs PUBLIC ${SBX_BIBLIOTHEQUES} sandboxer::gpu)
target_include_directories(sbx_moteurs PUBLIC moteurs ${CMAKE_BINARY_DIR}/genere)
if(MSVC)
  target_compile_options(sbx_moteurs PRIVATE /O2)
else()
  target_compile_options(sbx_moteurs PRIVATE -O3 -Wall -Wno-unknown-pragmas -Wno-unused-function)
endif()
if(EMSCRIPTEN)
  target_compile_options(sbx_moteurs PRIVATE -fexceptions)
endif()

# Windows : un seul exécutable, sans DLL de MinGW ni de libgomp à côté.
if(WIN32 AND NOT MSVC)
  target_link_options(sbx_moteurs INTERFACE -static -static-libgcc -static-libstdc++ -s)
endif()

# ---- Android : la coquille devient libmain.so, chargée par SDLActivity ----
if(ANDROID)
  set(SBX_SDL_DIR "" CACHE PATH "Sources de SDL2 (application/android/vendor)")
  set(SDL_SHARED ON CACHE BOOL "")
  set(SDL_STATIC OFF CACHE BOOL "")
  set(SDL_TEST OFF CACHE BOOL "")
  add_subdirectory("${SBX_SDL_DIR}" sdl EXCLUDE_FROM_ALL)
  add_library(main SHARED coquille/coquille.cpp)
  target_link_libraries(main PRIVATE sbx_moteurs SDL2::SDL2 log)
  return()
endif()

# ---- Banc en ligne de commande (sans SDL2) ----
add_executable(sandboxer-banc banc_cli.cpp)
target_link_libraries(sandboxer-banc PRIVATE sbx_moteurs)
add_executable(sandboxer-regression regression_cli.cpp)
target_link_libraries(sandboxer-regression PRIVATE sbx_moteurs)
add_executable(sandboxer-empreintes empreintes_cli.cpp)
target_link_libraries(sandboxer-empreintes PRIVATE sbx_moteurs)

# Essais physiques propres à chaque moteur enregistré.
include(CTest)
if(BUILD_TESTING AND NOT EMSCRIPTEN)
  add_executable(essai-sable-humide essais/sable_humide.cpp)
  target_link_libraries(essai-sable-humide PRIVATE sbx_moteurs)
  add_test(NAME sable-humide COMMAND essai-sable-humide)
  add_executable(essai-energie-grilles essais/energie_grilles.cpp)
  target_include_directories(essai-energie-grilles PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../engines/common
                                                        ${CMAKE_CURRENT_SOURCE_DIR}/../engines/include)
  target_link_libraries(essai-energie-grilles PRIVATE sandboxer::grid sandboxer::pbf sandboxer::pipes)
  add_test(NAME energie-grilles COMMAND essai-energie-grilles)
  add_executable(essai-mouillage-blocs essais/mouillage_blocs.cpp)
  target_link_libraries(essai-mouillage-blocs PRIVATE sbx_moteurs)
  add_test(NAME mouillage-blocs COMMAND essai-mouillage-blocs)
  add_executable(essai-mouillage-pixels ../engines/pixels/essai_energie.cpp
                 ../engines/pixels/cpp-sdl2/world.cpp)
  target_link_libraries(essai-mouillage-pixels PRIVATE sandboxer::common)
  add_test(NAME mouillage-pixels COMMAND essai-mouillage-pixels)
  add_executable(essai-mouillage-lbm ../engines/lbm/essai_energie.c)
  target_link_libraries(essai-mouillage-lbm PRIVATE sandboxer::common)
  if(NOT MSVC)
    target_link_libraries(essai-mouillage-lbm PRIVATE m)
  endif()
  add_test(NAME mouillage-lbm COMMAND essai-mouillage-lbm)
  add_executable(essai-confluence essais/confluence.cpp)
  target_link_libraries(essai-confluence PRIVATE sbx_moteurs)
  add_test(NAME confluence COMMAND essai-confluence)
  add_executable(essai-volumes essais/volumes.cpp)
  target_link_libraries(essai-volumes PRIVATE sbx_moteurs)
  # Les configurations avec le réglage gpu en marche sont longues en rendu
  # logiciel : l'intégration continue les lance à part (essai-volumes --exiger-gpu).
  add_test(NAME volumes COMMAND essai-volumes --sans-gpu)
  add_executable(essai-personnages essais/personnages.cpp)
  target_link_libraries(essai-personnages PRIVATE sbx_moteurs)
  add_test(NAME personnages COMMAND essai-personnages)
  add_test(NAME personnages-progression COMMAND essai-personnages --progression)
  add_executable(essai-impermeabilite essais/impermeabilite.cpp)
  target_link_libraries(essai-impermeabilite PRIVATE sbx_moteurs)
  add_test(NAME impermeabilite COMMAND essai-impermeabilite)
  add_executable(essai-lf-u essais/lf-u.cpp)
  # Ces essais construisent le monde LiquidFun lui-même : ils prennent le Box2D
  # embarqué (en-têtes et préfixage des noms), que les moteurs gardent privé.
  target_link_libraries(essai-lf-u PRIVATE sbx_moteurs sbx_liquidfun)
  add_test(NAME lf-u COMMAND essai-lf-u)
  # Essais propres à un moteur (ils construisent directement son monde).
  foreach(id principal mpm lf cfd_dem gic lgca)
    add_executable(essai-${id} essais/${id}.cpp)
    target_link_libraries(essai-${id} PRIVATE sbx_moteurs)
    if(id MATCHES "^(lf|cfd_dem|gic)$")
      target_link_libraries(essai-${id} PRIVATE sbx_liquidfun)
    endif()
    add_test(NAME ${id} COMMAND essai-${id})
  endforeach()
endif()

# ---- Coquille SDL2 ----
if(SBX_COQUILLE)
  add_executable(sandboxer coquille/coquille.cpp)
  target_link_libraries(sandboxer PRIVATE sbx_moteurs)
  if(EMSCRIPTEN)
    target_compile_options(sandboxer PRIVATE -sUSE_SDL=2)
    target_link_options(sandboxer PRIVATE -sUSE_SDL=2 -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=134217728)
    set_target_properties(sandboxer PROPERTIES SUFFIX ".html")
    target_link_options(sandboxer PRIVATE --shell-file ${CMAKE_SOURCE_DIR}/web/coquille.html)
  else()
    find_package(SDL2 REQUIRED)
    # SDL_MAIN_HANDLED : la coquille garde son propre main, sans SDL2main.
    if(TARGET SDL2::SDL2-static AND SBX_SDL_STATIQUE)
      target_link_libraries(sandboxer PRIVATE SDL2::SDL2-static)
    else()
      target_link_libraries(sandboxer PRIVATE SDL2::SDL2)
    endif()
    if(WIN32)
      set_target_properties(sandboxer PROPERTIES WIN32_EXECUTABLE ON)
    endif()

    # ---- Lanceur (Windows et Linux) ----
    add_executable(sandboxer-lanceur lanceur/lanceur.cpp)
    target_include_directories(sandboxer-lanceur PRIVATE ${CMAKE_BINARY_DIR}/genere)
    target_compile_features(sandboxer-lanceur PRIVATE cxx_std_17)
    if(TARGET SDL2::SDL2-static AND SBX_SDL_STATIQUE)
      target_link_libraries(sandboxer-lanceur PRIVATE SDL2::SDL2-static)
    else()
      target_link_libraries(sandboxer-lanceur PRIVATE SDL2::SDL2)
    endif()
    if(WIN32)
      set_target_properties(sandboxer-lanceur PROPERTIES WIN32_EXECUTABLE ON)
      target_link_libraries(sandboxer-lanceur PRIVATE winhttp)
      if(NOT MSVC)
        target_link_options(sandboxer-lanceur PRIVATE -static -static-libgcc -static-libstdc++ -s)
      endif()
    endif()
  endif()
endif()
