#!/bin/bash
# Lets this build update itself from a pretend release, and checks what comes of it, also when the
# release is false or broken. For a build machine with a desktop: on Ubuntu it installs the package.
# Run the build for this system first. On Ubuntu, without a screen:
#   dbus-run-session -- xvfb-run -a -s "-screen 0 1280x800x24 -noreset" tests/update.sh
# Without -noreset that screen starts afresh when its last program ends, and turns away one that starts just then.
# NEXT names a ready-built program that says it is 77.0.0, to save time when only this script changes.
set -u
here=$(cd "$(dirname "$0")/.." && pwd -P)
case $(uname -s) in Darwin) os=mac ;; Linux) os=linux ;; *) os=windows ;; esac
own_home=$HOME bad=0
cache=${BLOOD_CACHE_DIR:-$HOME/.cache/macrophage-build}
t=$(cd "$(mktemp -d)" && pwd -P)
[ $os = windows ] && t=$(cygpath -m "$t") && here=$(cygpath -m "$here")
site=$t/site run=$t/run shots=$t/shots
mkdir -p "$run" "$shots" "$site/latest/download" "$t/home"
port=8931
check() { if eval "$2"; then echo "ok    $1"; else echo "FAIL  $1"; bad=1; fi; }
wait_for() { local end=$((SECONDS + $1)); while [ $SECONDS -lt $end ]; do eval "$2" && return 0; sleep 0.2; done; return 1; }
hex() { od -An -v -tx1 | tr -d ' \n'; }

# ---- What differs: where the program is, and how to see and stop it ----
if [ $os = linux ]; then
    export HOME=$t/home XDG_DATA_HOME= XDG_CONFIG_HOME=
    data=$HOME/.local/share/macrophage pack=macrophage-linux.tar.gz inner=macrophage/macrophage
    first=/usr/lib/macrophage/macrophage next=$data/versions/77.0.0/macrophage
    all() { pgrep -f "[-]-data $run"; }
    pids() { for p in $(all); do [ "$(readlink "/proc/$p/exe")" = "$1" ] && echo "$p"; done; }
    stop() { pkill -f "[-]-data $run"; wait_for 5 '! all >/dev/null'; }
    now() { cat "$data/current" 2>/dev/null; }
    $(command -v sudo) dpkg -i "$here"/build/macrophage_*_amd64.deb >/dev/null || exit 1
    program=/usr/bin/macrophage
elif [ $os = mac ]; then
    pack=Macrophage-mac.zip inner=Macrophage.app/Contents/MacOS/macrophage
    mkdir "$t/Applications"; cp -R "$here/build/Macrophage.app" "$t/Applications/"
    program=$t/Applications/$inner first=$program next=$program
    all() { pgrep -f "[-]-data $run"; }
    pids() { pgrep -f "^$1 .*--data $run"; }
    stop() { pkill -f "[-]-data $run"; wait_for 5 '! all >/dev/null'; }
    now() { "$program" --version 2>/dev/null; }
else
    pack=Macrophage-windows.zip inner=Macrophage/Macrophage.exe
    mkdir "$t/place"; cp -R "$here/build/Macrophage" "$t/place/"
    program=$t/place/$inner first=$program next=$program
    all() { powershell -NoProfile -Command "(Get-Process Macrophage -ErrorAction SilentlyContinue).Id" | tr -d '\r' | grep .; }
    pids() { all; }
    stop() { powershell -NoProfile -Command "Get-Process Macrophage -ErrorAction SilentlyContinue | Stop-Process -Force"; wait_for 10 '! all >/dev/null'; }
    now() { "$program" --version 2>/dev/null | tr -d '\r'; }
fi
running() { [ -n "$(pids "$1")" ]; }
start() { "$program" --data "$run" --watch "$shots" --updates "http://127.0.0.1:$port" "$public" 2>>"$t/log" >/dev/null & }
squeeze() { # FOLDER FILE
    if [ $os = linux ]; then tar -czf "$2" -C "$1" macrophage
    elif [ $os = mac ]; then ditto -c -k "$1" "$2"
    else (cd "$1" && "$SYSTEMROOT/System32/tar.exe" -a -cf "$2" Macrophage); fi
}
trap 'stop; kill $web 2>/dev/null; rm -rf "$t"' EXIT

# ---- The version to update to ----
if [ -z "${NEXT:-}" ]; then
    echo "      building 77.0.0"
    mkdir "$t/src"; cp "$here"/*.blood "$here/package.lock" "$here"/cell_*.[cm] "$t/src/"
    sed 's/^pub const VERSION: str = .*/pub const VERSION: str = "77.0.0"/' "$here/update.blood" > "$t/src/update.blood"
    NEXT=$t/next.exe
    (cd "$t/src" && HOME=$own_home BLOOD_CACHE_DIR=$cache blood build . --release -o "$NEXT") || exit 1
    [ $os = linux ] && patchelf --set-rpath '$ORIGIN/lib' "$NEXT"
fi
seed=$(openssl rand -hex 32)
public=$( (printf '302e020100300506032b657004220420%s' "$seed" | perl -ne 'print pack("H*", $_)') | openssl pkey -inform DER -pubout -outform DER | tail -c 32 | hex)
export UPDATE_PUBLIC_KEY=$public
# release VERSION PROGRAM: what GitHub would have after a release
release() {
    local to=$site/download/v$1
    rm -rf "$t/pack" "$to"; mkdir -p "$t/pack" "$to"
    if [ $os = linux ]; then tar -xzf "$here/build/$pack" -C "$t/pack"
    elif [ $os = mac ]; then cp -R "$here/build/Macrophage.app" "$t/pack/"; cp "$here/mac/open.txt" "$t/pack/how to open macrophage.txt"
    else cp -R "$here/build/Macrophage" "$t/pack/"; cp "$here/windows/open.txt" "$t/pack/Macrophage/how to open macrophage.txt"; fi
    cp "$2" "$t/pack/$inner"; chmod +x "$t/pack/$inner"
    [ $os = mac ] && codesign --force --sign "${SIGN_AS:--}" "$t/pack/Macrophage.app" 2>/dev/null
    touch "$to/Macrophage-mac.zip" "$to/Macrophage-windows.zip" "$to/macrophage-linux.tar.gz"
    rm "$to/$pack"; squeeze "$t/pack" "$to/$pack"
    printf %s "$seed" | "$here/tools/list-update.sh" "$to" "$1"
    cp "$to/update.txt" "$site/latest/download/"
}
python=$(command -v python3 || command -v python)
"$python" -m http.server $port --bind 127.0.0.1 --directory "$site" >"$t/web.log" 2>&1 & web=$!

# ---- A list that somebody changed ----
release 77.0.0 "$NEXT"
sed 's/^macrophage 77/macrophage 78/' "$site/download/v77.0.0/update.txt" > "$site/latest/download/update.txt"
start
check "it starts" 'wait_for 30 "running $first"'
check "it asks for the list" 'wait_for 40 "grep -q update.txt $t/web.log"'
sleep 5
check "a list that was tampered with is ignored" '! grep -q "$pack" "$t/web.log" && running "$first"'
stop

# ---- The list is right but the file is not ----
release 77.0.0 "$NEXT"
echo more >> "$site/download/v77.0.0/$pack"
start
check "a file that was tampered with is fetched" 'wait_for 40 "grep -q $pack $t/web.log"'
sleep 5
check "and not used" '[ "$(now)" != 77.0.0 ] && running "$first"'
stop

# ---- As it should be ----
release 77.0.0 "$NEXT"
start
check "the new version takes over" 'wait_for 60 "[ \"\$(cat $run/started.txt 2>/dev/null)\" = 77.0.0 ]" && wait_for 5 "[ \"\$(now)\" = 77.0.0 ]"'
sleep 2
check "it runs, and the old one is gone" 'running "$next" && [ "$(all | wc -l)" -eq 1 ]'
[ $os = mac ] && check "macOS did not mark it as downloaded" '! xattr -r "$t/Applications/Macrophage.app" | grep -q quarantine' && check "its signature is whole" 'codesign --verify --deep --strict "$t/Applications/Macrophage.app"'
stop
start
check "it still starts as the new version" 'wait_for 20 "running $next" && [ "$(now)" = 77.0.0 ]'

# ---- One that says its version but does not open its window ----
if [ $os = windows ]; then
    powershell -NoProfile -Command "Add-Type -OutputType ConsoleApplication -OutputAssembly '$t/broken' -TypeDefinition 'public class P { public static int Main(string[] a) { if (a.Length > 0 && a[0] == \"--version\") { System.Console.WriteLine(\"78.0.0\"); return 0; } return 1; } }'" || bad=1
    [ -f "$t/broken" ] || cp "$t/broken.exe" "$t/broken"
else printf '#!/bin/sh\n[ "$1" = --version ] && echo 78.0.0 && exit 0\nexit 1\n' > "$t/broken"; fi
release 78.0.0 "$t/broken"
# It gets a second try, and the Mac waits its full minute each time.
check "a version that does not start is given up" 'wait_for 200 "[ \"\$(cat $run/refused.txt 2>/dev/null)\" = 78.0.0 ]"'
check "and the one before is back" 'wait_for 20 "running $next" && [ "$(now)" = 77.0.0 ]'
n=$(grep -c "v78.0.0" "$t/web.log"); check "after a second try" '[ "$n" -eq 2 ]'; sleep 7
check "it is not fetched again" '[ "$n" -gt 0 ] && [ "$(grep -c v78.0.0 "$t/web.log")" = "$n" ]'
[ $bad = 0 ] || { echo "---- log"; cat "$t/log"; tail -30 "$t/web.log"; ls -R "$t/place" "$t/Applications" "$t/home" "$run" 2>/dev/null | grep -v '^$' | head -60; all; }
exit $bad
