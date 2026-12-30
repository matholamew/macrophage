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
keychain=$work/sign.keychain-db
trap 'security delete-keychain "$keychain" 2>/dev/null || true; rm -rf "$work"' EXIT

ditto -x -k "$from/macrophage-mac/Macrophage.zip" "$work/mac"
app=$work/mac/Macrophage.app
password=$(openssl rand -hex 16)
security create-keychain -p "$password" "$keychain"
security unlock-keychain -p "$password" "$keychain"
(umask 077; printf %s "$MAC_CERTIFICATE" | base64 -D > "$work/c.p12")
security import "$work/c.p12" -k "$keychain" -P macrophage -T /usr/bin/codesign >/dev/null
rm "$work/c.p12"
security set-key-partition-list -S apple-tool:,apple: -s -k "$password" "$keychain" >/dev/null
security list-keychains -d user -s "$keychain" $(security list-keychains -d user | tr -d '"')
codesign --force --sign Macrophage --keychain "$keychain" "$app"
codesign --verify --deep --strict "$app"
# This is what macOS compares: the name and the certificate, not the build.
codesign -d -r- "$app" 2>&1 | tee "$work/requirement"
grep -q 'identifier "app.macrophage.mac" and certificate' "$work/requirement"

ditto -c -k --keepParent "$app" "$out/Macrophage-mac.zip"
mkdir "$work/windows" && cp -R "$from/macrophage-windows" "$work/windows/Macrophage"
(cd "$work/windows" && zip -qrX "$out/Macrophage-windows.zip" Macrophage)
cp "$from/macrophage-ubuntu/macrophage-linux.tar.gz" "$out/"
cp "$from/macrophage-ubuntu/"macrophage_*_amd64.deb "$out/macrophage-ubuntu.deb"
printf %s "$UPDATE_KEY" | "$here/tools/list-update.sh" "$out" "$version"
ls -l "$out"
if [ -n "${DRY_RUN:-}" ]; then exit 0; fi

# Nobody sees it until every file is there.
gh release create "v$version" --draft --target "$GITHUB_SHA" --title "Macrophage $version" --generate-notes "$out"/*
gh release edit "v$version" --draft=false --latest
