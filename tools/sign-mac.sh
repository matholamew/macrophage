#!/bin/bash
# Signs a Mac app with Macrophage's own certificate, given in MAC_CERTIFICATE as tools/make-keys.sh
# made it. macOS then sees every version as the same app.
#   tools/sign-mac.sh Macrophage.app
set -euo pipefail
app=$1
work=$(mktemp -d)
keychain=$work/sign.keychain-db
trap 'security delete-keychain "$keychain" 2>/dev/null || true; rm -rf "$work"' EXIT
password=$(openssl rand -hex 16)
security create-keychain -p "$password" "$keychain"
security unlock-keychain -p "$password" "$keychain"
(umask 077; printf %s "$MAC_CERTIFICATE" | base64 -D > "$work/c.p12")
security import "$work/c.p12" -k "$keychain" -P macrophage -T /usr/bin/codesign >/dev/null
security set-key-partition-list -S apple-tool:,apple: -s -k "$password" "$keychain" >/dev/null
# codesign only looks in keychains that are on this list. Deleting this one takes it off again.
security list-keychains -d user | tr -d '"' | sed 's/^ *//' > "$work/list"
others=()
while IFS= read -r one; do others+=("$one"); done < "$work/list"
security list-keychains -d user -s "$keychain" ${others[@]+"${others[@]}"}
# What is inside first, each part with what it is allowed.
codesign --force --sign Macrophage --keychain "$keychain" --entitlements "$(dirname "$0")/../mac/finder.entitlements" "$app/Contents/PlugIns/finder.appex"
codesign --force --sign Macrophage --keychain "$keychain" "$app"
codesign --verify --deep --strict "$app"
# This is what macOS compares: the name and the certificate, not the build.
codesign -d -r- "$app" 2>&1 | tee "$work/requirement"
grep -q 'identifier "app.macrophage.mac" and certificate' "$work/requirement"
