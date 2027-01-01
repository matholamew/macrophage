#!/bin/bash
# An experiment, to be removed: a downloaded copy, a second extension for a folder inside ours, and the dark look.
set -u
app=$HOME/Applications/Macrophage.app id=app.macrophage.mac.finder; t=$(mktemp -d); mkdir -p ~/trypics
spctl --status; rm -rf "$app"; pluginkit -m -v -i $id
for i in a b; do screencapture -x ~/trypics/$i.png; done
shoot() { screencapture -x $t/s.png; sips -Z 1000 -s format jpeg -s formatOptions 60 $t/s.png --out $t/s.jpg >/dev/null; base64 -i $t/s.jpg | tr -d '\n' | fold -w 4000 | sed "s/^/$1 /"; echo; }
cat > $t/c.m <<'M'
#import <Cocoa/Cocoa.h>
int main(int c, char **v) { CGPoint p = CGPointMake(atof(v[1]), atof(v[2])); int k[] = {kCGEventMouseMoved, kCGEventRightMouseDown, kCGEventRightMouseUp}; for (int i = 0; i < 3; i++) { CGEventPost(kCGHIDEventTap, CGEventCreateMouseEvent(NULL, k[i], p, 1)); usleep(200000); } sleep(4); for (int d = 1; d >= 0; d--) { CGEventPost(kCGHIDEventTap, CGEventCreateKeyboardEvent(NULL, 53, d)); usleep(100000); } }
M
clang -framework Cocoa $t/c.m -o $t/c
look() { osascript -e 'tell application "Finder"' -e activate -e 'close every window' -e 'open folder "trypics" of home' -e 'delay 1' -e 'set bounds of front window to {100,100,800,600}' -e 'set current view of front window to list view' -e 'end tell' >/dev/null; sleep 1; $t/c 450 190 & sleep 3; shoot $1; wait; osascript -e 'tell application "Finder" to close every window'; }
echo "== dark"; pkill -x macrophage; cp -R "$1" "$app"; open -g "$app"; sleep 12; defaults write -g AppleInterfaceStyle Dark; killall Finder; sleep 6; pgrep -fl finder.appex; look MOREA
echo "== beside another one"; tests/try/second.sh; sleep 3; look MOREB
rm -rf ~/Applications/Ttwo.app; pkill -x macrophage; rm -rf "$app"; sleep 2
echo "== downloaded"; cp -R "$1" "$app"; xattr -r -w com.apple.quarantine "01c3;65000000;Safari;11111111-2222-3333-4444-555555555555" "$app"
pluginkit -a "$app/Contents/PlugIns/finder.appex"; pluginkit -e use -i $id; killall Finder; sleep 8; pluginkit -m -v -i $id; pgrep -fl finder.appex || echo "not loaded"; look MOREC
/usr/bin/log show --last 3m --style compact --predicate '(process == "syspolicyd" OR process == "pkd" OR process == "amfid") AND eventMessage CONTAINS "macrophage"' | cut -c1-240 | tail -25
