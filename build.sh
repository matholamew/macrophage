#!/bin/sh
# Builds Macrophage.app into build/. The Blood compiler, if it is not there yet, goes into
# ~/Library/Caches/macrophage-build, or the folder named in MACROPHAGE_TOOLS.
#   ./build.sh           build and run the tests
#   ./build.sh install   also copy the app into ~/Applications
set -eu
here=$(cd "$(dirname "$0")" && pwd -P)
"$here/tools/version.sh" >/dev/null
real_home=$HOME
# Blood refuses a cache inside a git checkout, so none of this can live in the repo.
tools="${MACROPHAGE_TOOLS:-$real_home/Library/Caches/macrophage-build}"
mkdir -p "$tools/tmp"
export HOME="$tools" TMPDIR="$tools/tmp" BLOOD_CACHE_DIR="$tools/cache" BLOOD_PKG_CACHE="$tools/pkgs"
if [ ! -x "$tools/.blood/toolchains/v0.0.28/blood" ]; then
    curl -fsSL https://raw.githubusercontent.com/anomalyco/blood/v0.0.28/tools/install/install.sh -o "$tools/install-blood.sh"
    sh "$tools/install-blood.sh" --version 0.0.28 --root "$tools/.blood"
fi
export PATH="$tools/.blood/bin:$PATH"
# Nor may the cache be inside the package folder, so build from a copy that sits beside it.
rm -rf "$tools/src" && mkdir -p "$tools/src"
cp "$here"/*.blood "$here/package.lock" "$here"/cell_*.m "$here"/cell_*.c "$tools/src/"
cd "$tools/src"
blood test .
app="$here/build/Macrophage.app"
rm -rf "$app" && mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
blood build . --release -o "$app/Contents/MacOS/macrophage"
cp "$here/mac/Info.plist" "$app/Contents/"
cp "$here/mac/icon.icns" "$app/Contents/Resources/"
cp -R "$here/fonts" "$app/Contents/Resources/"
# The licenses of what is built into the app ask to be handed on with it.
mkdir -p "$app/Contents/Resources/licenses"
cp "$here/LICENSE" "$here/THIRD_PARTY.txt" "$app/Contents/Resources/licenses/"
cp "$tools/.blood/default/LICENSE" "$app/Contents/Resources/licenses/Blood-LICENSE.txt"
cp "$tools/.blood/default/THIRD-PARTY-NOTICES.md" "$app/Contents/Resources/licenses/Blood-THIRD-PARTY-NOTICES.md"
# The line in Finder's menu is a small program of its own, which Finder only loads when it is signed for a sandbox.
part="$app/Contents/PlugIns/finder.appex"
mkdir -p "$part/Contents/MacOS" "$part/Contents/Resources"
clang -fobjc-arc -fapplication-extension -O2 -Wall -Wextra -Wno-unused-parameter -Werror -mmacosx-version-min=15.0 -framework Cocoa -framework FinderSync \
    -framework UniformTypeIdentifiers -Wl,-e,_NSExtensionMain "$here/mac/finder.m" -o "$part/Contents/MacOS/finder"
sed "s/VERSION/$("$here/tools/version.sh")/" "$here/mac/finder.plist" > "$part/Contents/Info.plist"
sips -z 64 64 "$here/fonts/cell.png" --out "$part/Contents/Resources/cell.png" >/dev/null
# Without SIGN_AS the signature is only for this build. Releases are signed again, see tools/release.sh.
if [ -n "${SIGN_AS:-}" ]; then
    codesign --force --options runtime --timestamp --sign "$SIGN_AS" --entitlements "$here/mac/finder.entitlements" "$part"
    codesign --force --options runtime --timestamp --sign "$SIGN_AS" "$app"
else
    codesign --force --sign - --entitlements "$here/mac/finder.entitlements" "$part"
    codesign --force --sign - "$app"
fi
echo "Built $app"
if [ "${1:-}" = install ]; then
    mkdir -p "$real_home/Applications"
    rm -rf "$real_home/Applications/Macrophage.app"
    cp -R "$app" "$real_home/Applications/"
    echo "Installed in $real_home/Applications"
fi
