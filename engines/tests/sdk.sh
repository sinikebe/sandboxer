#!/bin/sh
# Vérifie le paquet des moteurs comme un jeu l'utilise (issue 72) :
#   - hôte en C seul, hôte en C++ seul et module partagé, contre le paquet installé ;
#   - jeu qui a son propre Box2D, jeu compilé par Clang ;
#   - hôtes en C++ seul et en C seul (tous les moteurs) qui ajoutent engines/ par
#     add_subdirectory, et jeu avec son propre Box2D depuis un chemin avec une espace ;
#   - paquet partagé : seuls les symboles du contrat (sbx_*) sont exportés.
# Usage : engines/tests/sdk.sh <paquet statique installé> [<paquet partagé installé>]
set -eu
ici=$(cd "$(dirname "$0")" && pwd)
statique=$(cd "$1" && pwd)
travail=$(mktemp -d)
trap 'rm -rf "$travail"' EXIT

essai() { # <nom> <dossier source> [options cmake]
    nom=$1; source=$2; shift 2
    echo "== $nom"
    cmake -S "$source" -B "$travail/$nom" -DCMAKE_BUILD_TYPE=Release "$@" > "$travail/$nom.log" 2>&1 \
        && cmake --build "$travail/$nom" -j >> "$travail/$nom.log" 2>&1 \
        || { cat "$travail/$nom.log"; echo "ECHEC $nom"; exit 1; }
    ctest --test-dir "$travail/$nom" --output-on-failure
}

essai c "$ici/c" -DCMAKE_PREFIX_PATH="$statique"
essai cxx "$ici/cxx" -DCMAKE_PREFIX_PATH="$statique"
essai module "$ici/module" -DCMAKE_PREFIX_PATH="$statique"
essai threads "$ici/threads" -DCMAKE_PREFIX_PATH="$statique"
essai box2d "$ici/box2d" -DCMAKE_PREFIX_PATH="$statique"
essai subdirectory "$ici/subdirectory" -DSBX_EXAMPLES=OFF
essai subdirectory-c "$ici/subdirectory-c"
# Même intégration par les sources depuis un chemin qui contient une espace,
# avec un jeu qui a son propre Box2D.
mkdir "$travail/avec espace"
cp -r "$ici/.." "$travail/avec espace/engines"
essai subdirectory-box2d "$travail/avec espace/engines/tests/subdirectory-box2d"
# Jeu compilé par un autre compilateur que celui du paquet (Clang, sans son OpenMP).
if command -v clang++ > /dev/null && command -v clang > /dev/null; then
    essai cxx-clang "$ici/cxx" -DCMAKE_PREFIX_PATH="$statique" -DCMAKE_CXX_COMPILER=clang++
    essai c-clang "$ici/c" -DCMAKE_PREFIX_PATH="$statique" -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
elif [ -n "${SBX_EXIGER_CLANG:-}" ]; then
    echo "ECHEC clang absent"; exit 1
fi
echo "== archives statiques : aucun nom global hors sbx"
intrus=$(for a in "$statique"/lib*/lib*.a; do nm -g --defined-only "$a" 2>/dev/null | awk 'NF==3 && $2!="W" && $2!="V" && $2!="u"{print $3}'; done \
    | c++filt | grep -v -E '^(sbx_|void sbx_|sbx::|sandboxer::|vases::|(guard variable|vtable|typeinfo|typeinfo name) for (sbx|sandboxer|vases|sbx_b2[A-Za-z0-9_]*)(::|$)|DW\.ref\.)' | sort -u || true)
if [ -n "$intrus" ]; then echo "ECHEC noms globaux sans préfixe :"; echo "$intrus" | head -20; exit 1; fi

if [ $# -ge 2 ]; then
    partage=$(cd "$2" && pwd)
    essai c-partage "$ici/c" -DCMAKE_PREFIX_PATH="$partage"
    essai cxx-partage "$ici/cxx" -DCMAKE_PREFIX_PATH="$partage"
    essai box2d-partage "$ici/box2d" -DCMAKE_PREFIX_PATH="$partage"
    essai threads-partage "$ici/threads" -DCMAKE_PREFIX_PATH="$partage"
    echo "== exports du paquet partagé"
    code=0
    for so in "$partage"/lib*/libsandboxer_*.so; do
        case "$so" in */libsandboxer_gpu.so) continue ;; esac # socle interne des moteurs GPU, en C++
        # Autorisés : le contrat (sbx_*) et les gabarits de la bibliothèque standard.
        intrus=$(nm -D --defined-only "$so" | awk '{print $3}' | grep -v -E '^(sbx_|_ZNSt|_ZNKSt|_ZSt|_ZTSSt|_ZTISt|_ZTVSt|_ZGVZNSt|_ZN9__gnu_cxx|_ZNK9__gnu_cxx|_ZTSN9__gnu_cxx|_ZTIN9__gnu_cxx|_ZTVN9__gnu_cxx)' || true)
        if ldd "$so" | grep "not found"; then
            echo "ECHEC $(basename "$so") ne retrouve pas une bibliothèque du paquet"; code=1
        fi
        if [ -n "$intrus" ]; then
            echo "ECHEC $(basename "$so") exporte des symboles privés :"; echo "$intrus" | head -20; code=1
        fi
    done
    [ "$code" -eq 0 ] && echo "seuls les symboles du contrat sont exportés"
    exit "$code"
fi
