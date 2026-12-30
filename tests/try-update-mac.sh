#!/bin/bash
# For a real Mac: offers the installed Macrophage a newer version from this computer, without GitHub.
# It shows what a build machine cannot: whether macOS asks for the screenshots folder again.
# Run tools/make-keys.sh --local first. Both versions are signed with its certificate.
#   tests/try-update-mac.sh prepare    replaces ~/Applications/Macrophage.app with this version.
#                                      Open it, and allow the screenshots folder if macOS asks.
#   tests/try-update-mac.sh update     offers it 77.0.0 until it has taken over, then stops offering
#   tests/try-update-mac.sh restore    puts back the app that `prepare` found, also after a test that
#                                      stopped halfway. Do this last: 77.0.0 is higher than any release,
#                                      so it would never update again.
set -euo pipefail
here=$(cd "$(dirname "$0")/.." && pwd -P)
keep="$HOME/Library/Application Support/Macrophage keys"
app=$HOME/Applications/Macrophage.app site=$HOME/Library/Caches/macrophage-try port=8932
data="$HOME/Library/Application Support/Macrophage" saved="$HOME/Library/Application Support/Macrophage before the try"
certificate() { MAC_CERTIFICATE=$(openssl base64 -in "$keep/certificate.p12"); export MAC_CERTIFICATE; }
quit() { pkill -x macrophage || true; sleep 1; }
case ${1:-} in
prepare)
    certificate
    "$here/build.sh"
    "$here/tools/sign-mac.sh" "$here/build/Macrophage.app"
    quit; mkdir -p "$HOME/Applications"
    # Only the first time: after that the installed one is already from this test.
    if [ ! -e "$saved" ]; then
        rm -rf "$saved.part"; mkdir -p "$saved.part"
        if [ -e "$app" ]; then cp -Rp "$app" "$saved.part/"; fi
        if [ -e "$data" ]; then cp -Rp "$data" "$saved.part/settings"; fi
        mv "$saved.part" "$saved"
    fi
    rm -rf "$app"; cp -R "$here/build/Macrophage.app" "$app"
    echo "Installed. Open $app now." ;;
update)
    [ -e "$saved" ] || { echo "Run this with prepare first." >&2; exit 1; }
    certificate
    openssl=${OPENSSL:-$(brew --prefix openssl@3 2>/dev/null || true)/bin/openssl}
    [ -x "$openssl" ] || { echo "This needs OpenSSL 3: brew install openssl@3" >&2; exit 1; }
    rm -rf "$site"; mkdir -p "$site/src" "$site/latest/download" "$site/download/v77.0.0"
    cp -R "$here"/. "$site/src/"; rm -rf "$site/src/build" "$site/src/.git"
    for f in update.blood package.blood mac/Info.plist; do
        sed "s/$("$here/tools/version.sh" | sed 's/[.]/[.]/g')/77.0.0/" "$here/$f" > "$site/src/$f"
    done
    "$site/src/build.sh"
    "$here/tools/sign-mac.sh" "$site/src/build/Macrophage.app"
    to=$site/download/v77.0.0
    ditto -c -k --keepParent "$site/src/build/Macrophage.app" "$to/Macrophage-mac.zip"
    touch "$to/Macrophage-windows.zip" "$to/macrophage-linux.tar.gz"
    public=$(cat "$keep/update-key.public")
    PATH="$(dirname "$openssl"):$PATH" UPDATE_PUBLIC_KEY=$public "$here/tools/list-update.sh" "$to" 77.0.0 < "$keep/update-key"
    cp "$to/update.txt" "$site/latest/download/"
    python3 -m http.server $port --bind 127.0.0.1 --directory "$site" >/dev/null 2>&1 & web=$!
    trap 'kill $web; rm -rf "$site"' EXIT
    quit; open -n -g "$app" --args --updates "http://127.0.0.1:$port" "$public"
    for _ in $(seq 60); do
        sleep 1
        [ "$("$app/Contents/MacOS/macrophage" --version 2>/dev/null)" = 77.0.0 ] || continue
        sleep 5; quit; open -g "$app"
        echo "77.0.0 has taken over. Did macOS ask for a folder? Take a screenshot to see that it is still caught."
        exit 0
    done
    echo "It did not take over within a minute." >&2; exit 1 ;;
restore)
    [ -e "$saved" ] || { echo "There is nothing to put back." >&2; exit 1; }
    quit; rm -rf "$app" "$site"
    if [ -e "$saved/settings" ]; then rm -rf "$data"; cp -Rp "$saved/settings" "$data"; fi
    if [ -e "$saved/Macrophage.app" ]; then cp -Rp "$saved/Macrophage.app" "$app"; open -g "$app"; fi
    rm -rf "$saved"
    echo "The app and its settings are as they were." ;;
*) sed -n '2,13p' "$0"; exit 2 ;;
esac
