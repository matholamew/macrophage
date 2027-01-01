#!/bin/bash
# Gives files to the installed app the way the right-click menu in Ubuntu's Files does, with the app running and
# without. Needs the package to be installed, and a screen:
#   dbus-run-session -- xvfb-run -a -s "-screen 0 1280x800x24 -noreset" tests/menu-linux.sh
set -u
here=$(cd "$(dirname "$0")/.." && pwd -P); t=$(mktemp -d); bad=0
export HOME=$t XDG_DATA_HOME= XDG_CONFIG_HOME=
results=$t/Pictures/Macrophage part=/usr/lib/x86_64-linux-gnu/nautilus/extensions-4/libnautilus-macrophage.so
trap 'kill $(jobs -p) 2>/dev/null; rm -rf "$t"' EXIT
check() { if eval "$2"; then echo "ok    $1"; else echo "FAIL  $1"; bad=1; fi; }
wait_for() { local end=$((SECONDS + $1)); while [ $SECONDS -lt $end ]; do eval "$2" && return 0; sleep 0.2; done; return 1; }
mkdir "$t/pics"; for n in "a b" "c é" d; do cp "$here/fonts/cell.png" "$t/pics/$n.png"; done
check "the part for Files is there, with all it needs" '[ -r $part ] && ! ldd $part | grep "not found"'
macrophage --shrink "$t/pics/a b.png" 2>"$t/log" & app=$!
check "it starts for a picture" 'wait_for 30 "[ -n \"\$(ls \"$results\" 2>/dev/null | grep \"^a b\")\" ]"'
sleep 6
check "the running one takes several" 'macrophage --shrink "$t/pics/c é.png" "$t/pics/d.png" && wait_for 20 "[ \$(ls \"$results\" | wc -l) -eq 3 ]"'
check "there is still one" 'kill -0 $app && [ "$(pgrep -cx macrophage)" -eq 1 ]'
check "no script beside the part for Files" '[ ! -e "$t/.local/share/nautilus/scripts/Shrink with macrophage" ]'
[ $bad = 0 ] || cat "$t/log"
exit $bad
