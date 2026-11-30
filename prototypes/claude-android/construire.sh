#!/bin/sh
# Construit bin/sandboxer-claude.apk (arm64-v8a et x86_64) depuis Linux.
#
# Avec le NDK (variable ANDROID_NDK_HOME) : compilation normale, OpenMP actif
# pour les passes de pression et le LBM.
# Sans NDK : clang du système + en-têtes minimaux de sans-ndk/ ; les moteurs
# tournent quand même, mais la passe de pression et le LBM sur un seul fil.
#
# Outils (Ubuntu/Debian) : clang lld openjdk (javac, keytool)
#   android-sdk-platform-23 aapt dalvik-exchange zipalign apksigner
# Les sources PC (../claude, ../claude-pression, ../claude-lbm) sont lues,
# jamais modifiées.
set -eu
ICI=$(cd "$(dirname "$0")" && pwd)
cd "$ICI"
SDK=${ANDROID_SDK_PLATFORM:-/usr/lib/android-sdk/platforms/android-23}
JAR=$SDK/android.jar
API=24
TRAVAIL=${TRAVAIL:-$ICI/build}
SORTIE=$ICI/bin/sandboxer-claude.apk
CLE=$ICI/cle-debug.keystore
rm -rf "$TRAVAIL"; mkdir -p "$TRAVAIL/classes" "$TRAVAIL/apk" "$ICI/bin"

SOURCES="jni/jni_sandboxer.c jni/margolus.c jni/pression.c jni/lbm.c jni/pool.c jni/mesure.c"
COMMUNS="-O3 -std=c11 -fPIC -shared -Wall -Wno-unused-function -Wno-unused-parameter -Wl,-z,max-page-size=16384 -Wl,--build-id=none -s"

if [ -n "${ANDROID_NDK_HOME:-}" ]; then
    CC=$(ls -d "$ANDROID_NDK_HOME"/toolchains/llvm/prebuilt/*/bin/clang | head -1)
    MODE="NDK ($ANDROID_NDK_HOME), OpenMP"
else
    CC=clang
    JDK=$(dirname "$(dirname "$(readlink -f "$(command -v javac)")")")
    MODE="sans NDK (clang système), pression et LBM sur 1 fil"
fi
echo "Compilation : $MODE"

for ABI in arm64-v8a x86_64; do
    case $ABI in
        arm64-v8a) CIBLE=aarch64-linux-android$API; EXTRA="-mno-outline-atomics" ;;
        x86_64)    CIBLE=x86_64-linux-android$API; EXTRA="-msse4.2 -mpopcnt" ;;
    esac
    mkdir -p "$TRAVAIL/apk/lib/$ABI"
    SO="$TRAVAIL/apk/lib/$ABI/libsandboxer.so"
    if [ -n "${ANDROID_NDK_HOME:-}" ]; then
        "$CC" --target=$CIBLE $COMMUNS $EXTRA -fopenmp -static-openmp -o "$SO" $SOURCES -lm
    else
        FAUX="$TRAVAIL/faux/$ABI"; mkdir -p "$FAUX"
        for b in c m; do
            clang --target=$CIBLE -fPIC -shared -nostdlib -fuse-ld=lld -fno-builtin -w \
                -Wl,-soname,lib$b.so -o "$FAUX/lib$b.so" sans-ndk/lib$b.c
        done
        clang --target=$CIBLE $COMMUNS $EXTRA -nostdlib -nostdlibinc -fuse-ld=lld \
            -isystem sans-ndk/include -I"$JDK/include" -I"$JDK/include/linux" \
            -Wl,--no-undefined -Wl,-z,now -Wl,--hash-style=both \
            -o "$SO" $SOURCES -L"$FAUX" -lc -lm
    fi
done

javac -nowarn -Xlint:-options -source 8 -target 8 -bootclasspath "$JAR" -d "$TRAVAIL/classes" java/fr/sandboxer/claude/*.java
dalvik-exchange --dex --output="$TRAVAIL/apk/classes.dex" "$TRAVAIL/classes"
aapt package -f -0 arsc -M AndroidManifest.xml -S res -I "$JAR" -F "$TRAVAIL/brut.apk"
(cd "$TRAVAIL/apk" && aapt add "$TRAVAIL/brut.apk" classes.dex lib/arm64-v8a/libsandboxer.so lib/x86_64/libsandboxer.so >/dev/null)
zipalign -f -p 4 "$TRAVAIL/brut.apk" "$TRAVAIL/aligne.apk"

# Clé de test publique (mot de passe « android ») : elle ne protège rien, elle
# permet seulement d'installer une nouvelle version par-dessus l'ancienne.
if [ ! -f "$CLE" ]; then
    keytool -genkeypair -keystore "$CLE" -storepass android -keypass android -alias sandboxer \
        -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=Sandboxer prototype" >/dev/null 2>&1
fi
apksigner sign --ks "$CLE" --ks-pass pass:android --key-pass pass:android --ks-key-alias sandboxer \
    --min-sdk-version $API --out "$SORTIE" "$TRAVAIL/aligne.apk"
apksigner verify "$SORTIE"
rm -f "$SORTIE.idsig"
echo "APK : $SORTIE ($(wc -c < "$SORTIE") octets)"
