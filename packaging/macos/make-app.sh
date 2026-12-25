#!/bin/sh
# Builds Lyren.app from a macOS build directory, bundling every Homebrew dylib it links.
# Usage: [LYREN_CODESIGN_IDENTITY=<identity>] packaging/macos/make-app.sh <build-dir> [<output-dir>]
# Sign with a real identity so Keychain "Always Allow" survives rebuilds; ad-hoc (-) is the default.
set -eu
build=${1:?usage: make-app.sh <build-dir> [<output-dir>]}
out=${2:-$build}
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=$out/Lyren.app
contents=$app/Contents
frameworks=$contents/Frameworks
version=$(sed -n 's/^project(lyren VERSION \([0-9.]*\).*/\1/p' "$root/CMakeLists.txt")

rm -rf "$app"
mkdir -p "$contents/MacOS" "$contents/Resources" "$frameworks"
sed "s/@VERSION@/$version/g" "$here/Info.plist.in" >"$contents/Info.plist"
cp "$build/lyren" "$contents/MacOS/lyren"
strip -S "$contents/MacOS/lyren"

iconset=$(mktemp -d)/lyren.iconset
swift "$here/icon.swift" "$root/assets/lyren.svg" "$iconset"
iconutil -c icns -o "$contents/Resources/lyren.icns" "$iconset"
rm -rf "$(dirname "$iconset")"

# Copies every non-system dependency of $1 (built from $2) into Frameworks, recursively,
# and points the references there. Subshells keep the recursion's variables apart.
relink() {
    file=$1 src=$2
    otool -L "$file" | tail -n +2 | awk '{print $1}' | while read -r dep; do
        case $dep in
        /System/* | /usr/lib/*) continue ;;
        @rpath/* | @loader_path/*) path=$(dirname "$src")/${dep#*/} ;;
        *) path=$dep ;;
        esac
        name=$(basename "$dep")
        [ "$name" = "$(basename "$file")" ] && continue
        if [ ! -e "$frameworks/$name" ]; then
            cp "$path" "$frameworks/$name"
            chmod u+w "$frameworks/$name"
            install_name_tool -id "@executable_path/../Frameworks/$name" "$frameworks/$name" 2>/dev/null
            (relink "$frameworks/$name" "$(realpath "$path")")
        fi
        install_name_tool -change "$dep" "@executable_path/../Frameworks/$name" "$file" 2>/dev/null
    done
}
relink "$contents/MacOS/lyren" "$build/lyren"

# Homebrew's libraries are built for the macOS they were installed on; the bundle needs the newest of them.
minimum=$(otool -l "$contents/MacOS/lyren" "$frameworks"/*.dylib | awk '$1 == "minos" {print $2}' | sort -V | tail -n 1)
plutil -insert LSMinimumSystemVersion -string "$minimum" "$contents/Info.plist"

identity=${LYREN_CODESIGN_IDENTITY:--}
# Notarisation wants the hardened runtime, which loads only libraries of the same team; ad-hoc signatures have none.
set --
[ "$identity" = - ] || set -- --options runtime --timestamp
codesign --force --sign "$identity" "$@" "$frameworks"/*.dylib
codesign --force --sign "$identity" "$@" "$app"
echo "$app"
