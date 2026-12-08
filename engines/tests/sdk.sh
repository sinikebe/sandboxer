#!/bin/sh
# Vérifie le paquet des moteurs comme un jeu l'utilise (issue 72) :
#   - hôte en C seul, hôte en C++ seul et module partagé, contre le paquet installé ;
#   - hôte en C++ seul qui ajoute engines/ par add_subdirectory ;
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
essai subdirectory "$ici/subdirectory" -DSBX_EXAMPLES=OFF

if [ $# -ge 2 ]; then
    partage=$(cd "$2" && pwd)
    essai c-partage "$ici/c" -DCMAKE_PREFIX_PATH="$partage"
    essai cxx-partage "$ici/cxx" -DCMAKE_PREFIX_PATH="$partage"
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
