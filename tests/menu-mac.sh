#!/bin/bash
# Right-clicks pictures in a real Finder window and clicks "Shrink with macrophage", with the app running and
# without. It reads the menu off the screen. It puts the app in ~/Applications and uses the usual folders and the
# screen, so it is meant for a build machine.
#   tests/menu-mac.sh build/Macrophage.app
set -u
t=$(mktemp -d); mine=$HOME/menu-test; results=$HOME/Pictures/Macrophage; bad=0 n=0 id=app.macrophage.mac.finder
app=$HOME/Applications/Macrophage.app; choices="$HOME/Library/Application Support/Macrophage/choices.txt"
[ -e "$app" ] && { echo "$app is there already"; exit 1; }
trap 'pkill -x macrophage; rm -rf "$t" "$mine" "$app"' EXIT
check() { if eval "$2"; then echo "ok    $1"; else echo "FAIL  $1"; bad=1; fi; }
wait_for() { local end=$((SECONDS + $1)); while [ $SECONDS -lt $end ]; do eval "$2" && return 0; sleep 0.3; done; return 1; }
many() { ls "$results" 2>/dev/null | grep -c "^$1"; }
shoot() { n=$((n + 1)); screencapture -x "$t/s.png" && sips -Z 1100 -s format jpeg -s formatOptions 60 "$t/s.png" --out "$t/s.jpg" >/dev/null && base64 -i "$t/s.jpg" | tr -d '\n' | fold -w 4000 | sed "s/^/MENU$n /"; echo; }
mkdir -p "$mine/several" "$HOME/Applications"
cat > "$t/h.m" <<'M'
#import <Cocoa/Cocoa.h>
#import <Vision/Vision.h>
static void mouse(CGEventType k, CGPoint p, CGMouseButton b) { CGEventPost(kCGHIDEventTap, CGEventCreateMouseEvent(NULL, k, p, b)); usleep(150000); }
static void press(CGPoint p, bool right) {
    mouse(kCGEventMouseMoved, p, 0);
    mouse(right ? kCGEventRightMouseDown : kCGEventLeftMouseDown, p, right); mouse(right ? kCGEventRightMouseUp : kCGEventLeftMouseUp, p, right);
}
// Where these words are on the screen: a picture of it at argument 2, the words at argument 3.
static bool find(const char *file, NSString *words, CGPoint *at) {
    CGSize s = CGDisplayBounds(CGMainDisplayID()).size;
    VNRecognizeTextRequest *r = [VNRecognizeTextRequest new]; r.usesLanguageCorrection = NO;
    [[[VNImageRequestHandler alloc] initWithURL:[NSURL fileURLWithPath:@(file)] options:@{}] performRequests:@[r] error:nil];
    for (VNRecognizedTextObservation *o in r.results) {
        if (![[o topCandidates:1].firstObject.string.lowercaseString containsString:words.lowercaseString]) continue;
        *at = CGPointMake(CGRectGetMidX(o.boundingBox) * s.width, (1 - CGRectGetMidY(o.boundingBox)) * s.height); return true;
    }
    return false;
}
int main(int c, char **v) {
    @autoreleasepool {
        CGPoint p;
        if (!strcmp(v[1], "make")) for (int i = 2; i < c; i++) {
            NSBitmapImageRep *b = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL pixelsWide:900 pixelsHigh:600 bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:0 bitsPerPixel:0];
            NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithBitmapImageRep:b];
            [[NSColor colorWithHue:i / 9.0 saturation:.7 brightness:.9 alpha:1] set]; NSRectFill(NSMakeRect(0, 0, 900, 600));
            [[b representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:@(v[i]) atomically:NO];
        }
        if (!strcmp(v[1], "see")) return !find(v[2], @(v[3]), &p);
        if (!strcmp(v[1], "click") || !strcmp(v[1], "right")) { if (!find(v[2], @(v[3]), &p)) return 1; press(p, v[1][0] == 'r'); }
        if (!strcmp(v[1], "escape")) for (int d = 1; d >= 0; d--) { CGEventPost(kCGHIDEventTap, CGEventCreateKeyboardEvent(NULL, 53, d)); usleep(100000); }
        if (!strcmp(v[1], "clip")) printf("%lu\n", [NSPasteboard.generalPasteboard readObjectsForClasses:@[NSURL.class] options:nil].count);
    }
}
M
clang -fobjc-arc -framework Cocoa -framework Vision "$t/h.m" -o "$t/h" || exit 1
"$t/h" make "$mine/first.png" "$mine/late.png" "$mine/newer.png" "$mine/several/two a.png" "$mine/several/two b.png" "$mine/several/two é.png"; echo words > "$mine/words.txt"
line="Shrink with macrophage"
state() { pluginkit -m -i $id | cut -c1; }
# menu NAME FILE...: chooses the files and opens the menu on the one that shows NAME
menu() {
    local name=$1; shift; "$t/h" escape
    osascript - "$@" >/dev/null <<'A'
on run v
    set all to {}
    repeat with f in v
        set end of all to (POSIX file f) as alias
    end repeat
    tell application "Finder"
        activate
        close every window
        open container of (item 1 of all)
        delay 1
        set bounds of front window to {60, 100, 760, 560}
        set current view of front window to list view
        select all
        delay 1
    end tell
end run
A
    screencapture -x "$t/w.png"; "$t/h" right "$t/w.png" "$name" || echo "      $name is not on the screen"; sleep 2; screencapture -x "$t/w.png"
}
offers() { "$t/h" see "$t/w.png" "$line"; }
pick() { "$t/h" click "$t/w.png" "$line"; }

cp -R "$1" "$app"; open -g "$app"
check "it switches itself on" 'wait_for 30 "[ \"\$(state)\" = + ]"'
check "Finder loads it without starting again" 'wait_for 30 "pgrep -f finder.appex >/dev/null"'
sleep 8
menu first.png "$mine/first.png"; shoot
check "it is in the menu itself" offers
check "a click shrinks that picture" 'pick && wait_for 20 "[ \$(many first) -eq 1 ]"'
sleep 7
menu words.txt "$mine/words.txt"; check "it is not offered for other files" '! offers'; "$t/h" escape
menu words.txt "$mine/words.txt" "$mine/late.png"; check "nor when one of them is no picture" '! offers'; "$t/h" escape
menu "two b.png" "$mine/several/two a.png" "$mine/several/two b.png" "$mine/several/two é.png"
check "several go in together" 'pick && wait_for 20 "[ \$(many two) -eq 3 ]"'
sleep 7; shoot
check "all of them are on the clipboard" '[ "$("$t/h" clip)" -eq 3 ]'
pkill -x macrophage; sleep 2
menu late.png "$mine/late.png"
check "it starts for a picture when it was not running" 'pick && wait_for 40 "[ \$(many late) -eq 1 ]"'
check "the originals are kept" '[ "$(ls "$mine" "$mine/several" | grep -c png)" -eq 6 ]'
check "one macrophage" '[ "$(pgrep -x macrophage | wc -l)" -eq 1 ]'
# As an update does it: another app in the same place, while Finder goes on.
pkill -x macrophage; sleep 1; mv "$app" "$t/old.app"; cp -R "$1" "$app"; rm -rf "$t/old.app"; open -g "$app"; sleep 12
menu newer.png "$mine/newer.png"
shoot; check "it still works after an update" 'pick && wait_for 20 "[ \$(many newer) -eq 1 ]"'
# Switched off in System Settings, and then here.
pkill -x macrophage; pluginkit -e ignore -i $id; open -g "$app"; sleep 10
check "switched off in System Settings, it stays off" '[ "$(state)" = - ]'
pkill -x macrophage; sleep 1; cp "$choices" "$t/choices" 2>/dev/null; echo "menu 0" > "$choices"; pluginkit -e use -i $id; open -g "$app"
check "switched off in the settings, it goes" 'wait_for 20 "[ \"\$(state)\" = - ]"'
sleep 3; menu first.png "$mine/first.png"; check "and is out of the menu" '! offers'; "$t/h" escape
pkill -x macrophage; if [ -e "$t/choices" ]; then cp "$t/choices" "$choices"; else rm "$choices"; fi
exit $bad
