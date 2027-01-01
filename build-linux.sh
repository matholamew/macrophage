#!/bin/sh
# Builds build/macrophage_<version>_amd64.deb for Ubuntu 24.04 and later, and the same program as
# build/macrophage-linux.tar.gz, which is what an installed copy fetches to update itself.
# Needs Blood 0.0.28 on the path and the packages that .github/workflows/build.yml installs.
set -eu
here=$(cd "$(dirname "$0")" && pwd -P)
version=$("$here/tools/version.sh")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
# Blood refuses a cache inside the package folder; ~/.cache is outside it.
export BLOOD_CACHE_DIR="${BLOOD_CACHE_DIR:-$HOME/.cache/macrophage-build}" BLOOD_CC="${BLOOD_CC:-clang-19}"
cd "$here"
blood test .
root="$work/root"
app="$root/usr/lib/macrophage"
mkdir -p "$app/lib" "$root/usr/bin" "$root/usr/share/applications" \
    "$root/usr/share/icons/hicolor/512x512/apps" "$root/usr/share/doc/macrophage" "$root/DEBIAN"
blood build . --release -o "$app/macrophage"
cp -L "${WGPU_LIB:-/usr/local/lib/libwgpu_native.so}" "$app/lib/libwgpu_native.so"
patchelf --set-rpath '$ORIGIN/lib' "$app/macrophage"
cp -R fonts "$app/"
ln -s ../lib/macrophage/macrophage "$root/usr/bin/macrophage"
# The line in the menu of Ubuntu's Files. That program loads it, so it is a library of its own.
files="$root/usr/lib/x86_64-linux-gnu/nautilus/extensions-4"
mkdir -p "$files"
"$BLOOD_CC" -std=c23 -O2 -Wall -Wextra -Werror -shared -fPIC linux/files_menu.c -o "$files/libnautilus-macrophage.so" $(pkg-config --cflags --libs libnautilus-extension-4)
cp linux/macrophage.desktop "$root/usr/share/applications/"
cp fonts/cell.png "$root/usr/share/icons/hicolor/512x512/apps/macrophage.png"
# The licenses of what is built in ask to be handed on with it.
cp THIRD_PARTY.txt "$root/usr/share/doc/macrophage/copyright"
cp LICENSE linux/licenses/* "$root/usr/share/doc/macrophage/"
blood_home="${BLOOD_ROOT:-$HOME/.blood}/default"
for f in LICENSE THIRD-PARTY-NOTICES.md UNICODE-LICENSE.txt; do cp "$blood_home/$f" "$root/usr/share/doc/macrophage/Blood-$f"; done
mkdir -p "$work/update" && cp -R "$app" "$work/update/macrophage" && cp -R "$root/usr/share/doc/macrophage" "$work/update/macrophage/licenses"
sed "s/@VERSION@/$version/" linux/control > "$root/DEBIAN/control"
chmod -R u=rwX,go=rX "$root" "$work/update"
mkdir -p build
tar -czf build/macrophage-linux.tar.gz --owner=0 --group=0 -C "$work/update" macrophage
dpkg-deb --root-owner-group --build "$root" "build/macrophage_${version}_amd64.deb"
