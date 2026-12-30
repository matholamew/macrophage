#!/bin/sh
# Builds Macrophage.app into build/. The Blood compiler, if it is not there yet, goes into .tools/.
#   ./build.sh           build and run the tests
#   ./build.sh install   also copy the app into ~/Applications
set -eu
here=$(cd "$(dirname "$0")" && pwd -P)
real_home=$HOME
tools="$here/.tools"
mkdir -p "$tools/tmp"
export HOME="$tools" TMPDIR="$tools/tmp" BLOOD_CACHE_DIR="$tools/cache" BLOOD_PKG_CACHE="$tools/pkgs"
if [ ! -x "$tools/.blood/bin/blood" ]; then
    curl -fsSL https://raw.githubusercontent.com/anomalyco/blood/v0.0.28/tools/install/install.sh -o "$tools/install-blood.sh"
    sh "$tools/install-blood.sh" --version 0.0.28 --root "$tools/.blood"
fi
export PATH="$tools/.blood/bin:$PATH"
# Blood refuses a cache inside the package folder, so build from a copy that sits beside the cache.
rm -rf "$tools/src" && mkdir -p "$tools/src"
cp "$here"/*.blood "$here/package.lock" "$here"/cell_mac.m "$here"/cell_stub.c "$tools/src/"
cd "$tools/src"
blood test .
app="$here/build/Macrophage.app"
rm -rf "$app" && mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
blood build . --release -o "$app/Contents/MacOS/macrophage"
cp "$here/mac/Info.plist" "$app/Contents/"
cp "$here/mac/icon.icns" "$app/Contents/Resources/"
cp -R "$here/fonts" "$app/Contents/Resources/"
codesign --force --sign "${SIGN_AS:--}" "$app"
echo "Built $app"
if [ "${1:-}" = install ]; then
    mkdir -p "$real_home/Applications"
    rm -rf "$real_home/Applications/Macrophage.app"
    cp -R "$app" "$real_home/Applications/"
    echo "Installed in $real_home/Applications"
fi
