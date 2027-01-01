#!/bin/bash
# Right-clicks pictures in a real Finder window and picks "Shrink with macrophage", with the app running and
# without. It puts the app in ~/Applications and uses the usual folders, so it is meant for a build machine.
#   tests/menu-mac.sh build/Macrophage.app
set -u
t=$(mktemp -d); mine=$HOME/menu-test; results=$HOME/Pictures/Macrophage; bad=0 n=0
app=$HOME/Applications/Macrophage.app
[ -e "$app" ] && { echo "$app is there already"; exit 1; }
trap 'pkill -x macrophage; rm -rf "$t" "$mine" "$app"' EXIT
check() { if eval "$2"; then echo "ok    $1"; else echo "FAIL  $1"; bad=1; fi; }
wait_for() { local end=$((SECONDS + $1)); while [ $SECONDS -lt $end ]; do eval "$2" && return 0; sleep 0.3; done; return 1; }
many() { ls "$results" 2>/dev/null | grep -c "^$1"; }
shoot() { n=$((n + 1)); screencapture -x "$t/s.png" && sips -Z 1100 -s format jpeg -s formatOptions 60 "$t/s.png" --out "$t/s.jpg" >/dev/null && base64 -i "$t/s.jpg" | tr -d '\n' | fold -w 4000 | sed "s/^/MENU$n /"; echo; }
mkdir -p "$mine" "$HOME/Applications"
cat > "$t/h.m" <<'M'
#import <Cocoa/Cocoa.h>
int main(int c, char **v) {
    @autoreleasepool {
        if (!strcmp(v[1], "make")) for (int i = 2; i < c; i++) {
            NSBitmapImageRep *b = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL pixelsWide:900 pixelsHigh:600 bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:0 bitsPerPixel:0];
            NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithBitmapImageRep:b];
            [[NSColor colorWithHue:i / 9.0 saturation:.7 brightness:.9 alpha:1] set]; NSRectFill(NSMakeRect(0, 0, 900, 600));
            [[b representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:@(v[i]) atomically:NO];
        }
        if (!strcmp(v[1], "pick")) {
            NSMutableArray *all = [NSMutableArray new];
            for (int i = 2; i < c; i++) [all addObject:[NSURL fileURLWithPath:@(v[i])]];
            NSPasteboard *b = [NSPasteboard pasteboardWithUniqueName]; [b clearContents]; [b writeObjects:all];
            BOOL ok = NSPerformService(@"Shrink with macrophage", b); printf("service %d\n", ok); return !ok;
        }
        if (!strcmp(v[1], "clip")) printf("%lu\n", [NSPasteboard.generalPasteboard readObjectsForClasses:@[NSURL.class] options:nil].count);
    }
}
M
clang -fobjc-arc -framework Cocoa "$t/h.m" -o "$t/h" || exit 1
"$t/h" make "$mine/one.png" "$mine/two a.png" "$mine/two b.png" "$mine/two é.png" "$mine/late.png"; echo words > "$mine/words.txt"
cp -R "$1" "$app"; open -g "$app"
check "macOS knows about it" 'wait_for 30 "/System/Library/CoreServices/pbs -dump_pboard 2>/dev/null | grep -q \"Shrink with macrophage\""'
sleep 10

cat > "$t/menu.applescript" <<'A'
on run v
    set f to POSIX file (item 1 of v) as alias
    tell application "Finder"
        activate
        reveal f
        delay 2
        set current view of front window to list view
        select f
        delay 1
    end tell
    tell application "System Events" to tell process "Finder"
        set said to ""
        set r to first row of outline 1 of scroll area 1 of splitter group 1 of splitter group 1 of window 1 whose selected is true
        ignoring application responses
            perform action "AXShowMenu" of (UI element 1 of r)
        end ignoring
    end tell
end run
A
cat > "$t/read.applescript" <<'A'
tell application "System Events" to tell process "Finder"
    set out to ""
    repeat with e in (entire contents of window 1)
        try
            if role of e is "AXMenuItem" and name of e is not missing value then set out to out & name of e & linefeed
        end try
    end repeat
    return out
end tell
A
osascript "$t/menu.applescript" "$mine/one.png"; sleep 2; shoot
timeout=20; (perl -e 'alarm 25; exec @ARGV' osascript "$t/read.applescript") | tee "$t/lines"
osascript -e 'tell application "System Events" to key code 53'; sleep 1

check "picking it shrinks that picture" '"$t/h" pick "$mine/one.png" && wait_for 20 "[ \$(many one) -eq 1 ]"'
sleep 7
check "several go in together" '"$t/h" pick "$mine"/two*.png && wait_for 20 "[ \$(many two) -eq 3 ]"'
sleep 7; shoot
check "all of them are on the clipboard" '[ "$("$t/h" clip)" -eq 3 ]'
pkill -x macrophage; sleep 2
check "it starts for a picture when it was not running" '"$t/h" pick "$mine/late.png" && wait_for 40 "[ \$(many late) -eq 1 ]"'
check "the originals are kept" '[ "$(ls "$mine" | wc -l)" -eq 6 ]'
check "one macrophage" '[ "$(pgrep -x macrophage | wc -l)" -eq 1 ]'
exit $bad
