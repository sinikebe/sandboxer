#!/bin/sh
set -eu
cd "$(dirname "$0")"
version=2.32.10
expected=5f5993c530f084535c65a6879e9b26ad441169b3e25d789d83287040a9ca5165
mkdir -p vendor
if [ -f "vendor/SDL2-$version/CMakeLists.txt" ]; then exit 0; fi
temp=$(mktemp -d vendor/.sdl.XXXXXX)
trap 'rm -rf "$temp"' EXIT
# Both official release hosts serve the same archive, verified below.
archive="SDL2-$version.tar.gz"
download() {
    curl --fail --location --silent --show-error --connect-timeout 10 --max-time 120 \
        --retry 1 "$1" -o "$temp/sdl.tar.gz"
}
download "https://github.com/libsdl-org/SDL/releases/download/release-$version/$archive" ||
    download "https://www.libsdl.org/release/$archive"
if command -v sha256sum >/dev/null; then
    actual=$(sha256sum "$temp/sdl.tar.gz" | cut -d' ' -f1)
else
    actual=$(shasum -a 256 "$temp/sdl.tar.gz" | cut -d' ' -f1)
fi
[ "$actual" = "$expected" ] || { echo "Archive SDL2 : SHA-256 incorrect" >&2; exit 1; }
tar -xzf "$temp/sdl.tar.gz" -C "$temp"
mv "$temp/SDL2-$version" vendor/
