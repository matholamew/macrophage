#!/bin/bash
# Publishes the version in the sources, from the files that the builds of this same run made. Runs on
# GitHub, on a Mac, in the only job that can read the secrets; it uses nobody else's actions.
#   tools/release.sh FOLDER      with macrophage-mac, macrophage-windows and macrophage-ubuntu in it
# With DRY_RUN=1 it does everything but publish.
set -euo pipefail
here=$(cd "$(dirname "$0")/.." && pwd -P)
from=$(cd "$1" && pwd -P)
version=$("$here/tools/version.sh")
: "${UPDATE_KEY:?is not set}" "${MAC_CERTIFICATE:?is not set}"
export PATH="$(brew --prefix openssl@3)/bin:$PATH"
work=$(mktemp -d); out=$work/out; mkdir "$out"
trap 'rm -rf "$work"' EXIT

ditto -x -k "$from/macrophage-mac/Macrophage.zip" "$work/mac"
app=$work/mac/Macrophage.app
"$here/tools/sign-mac.sh" "$app"

cp "$here/mac/open.txt" "$work/mac/how to open macrophage.txt"
ditto -c -k "$work/mac" "$out/Macrophage-mac.zip"
mkdir "$work/windows" && cp -R "$from/macrophage-windows" "$work/windows/Macrophage"
cp "$here/windows/open.txt" "$work/windows/Macrophage/how to open macrophage.txt"
(cd "$work/windows" && zip -qrX "$out/Macrophage-windows.zip" Macrophage)
cp "$from/macrophage-ubuntu/macrophage-linux.tar.gz" "$out/"
cp "$from/macrophage-ubuntu/"macrophage_*_amd64.deb "$out/macrophage-ubuntu.deb"
printf %s "$UPDATE_KEY" | "$here/tools/list-update.sh" "$out" "$version"
ls -l "$out"
if [ -n "${DRY_RUN:-}" ]; then exit 0; fi

# Nobody sees it until every file is there.
gh release create "v$version" --draft --target "$GITHUB_SHA" --title "macrophage $version" --notes-file "$here/tools/release-notes.md" --generate-notes "$out"/*
gh release edit "v$version" --draft=false --latest
