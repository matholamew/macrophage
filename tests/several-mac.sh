#!/bin/bash
# Gives the built app six screenshots at once on a real desktop, one of them no picture, and looks at what
# comes of it. It moves the pointer and uses the clipboard, so it is meant for a build machine. The pictures it
# takes of the screen are printed as "MAC1 ..." lines.
#   tests/several-mac.sh build/Macrophage.app/Contents/MacOS/macrophage
set -u
here=$(cd "$(dirname "$0")" && pwd -P); t=$(mktemp -d); mkdir "$t/data" "$t/shots" "$t/new"; bad=0
trap 'kill $app 2>/dev/null; rm -rf "$t"' EXIT
app=
check() { if eval "$2"; then echo "ok    $1"; else echo "FAIL  $1"; bad=1; fi; }
clang -fobjc-arc -framework Cocoa -framework Metal -framework QuartzCore -framework Carbon -framework ImageIO -framework ServiceManagement -Wl,-undefined,dynamic_lookup "$here/grab_mac.m" -o "$t/grab" || exit 1
"$t/grab" || bad=1
cat > "$t/desk.m" <<'M'
#import <Cocoa/Cocoa.h>
int main(int c, char **v) {
    @autoreleasepool {
        if (c == 3) { CGWarpMouseCursorPosition(CGPointMake(atof(v[1]), atof(v[2]))); return 0; }
        if (c == 2) for (int i = 1; i < 7; i++) {
            NSBitmapImageRep *b = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL pixelsWide:1200 pixelsHigh:800 bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:0 bitsPerPixel:0];
            NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithBitmapImageRep:b];
            [[NSColor colorWithHue:i / 7.0 saturation:.7 brightness:.9 alpha:1] set]; NSRectFill(NSMakeRect(0, 0, 1200, 800));
            [[NSString stringWithFormat:@"%d", i] drawAtPoint:NSMakePoint(450, 150) withAttributes:@{ NSFontAttributeName: [NSFont boldSystemFontOfSize:450] }];
            NSData *d = i == 4 ? [@"words" dataUsingEncoding:NSUTF8StringEncoding] : [b representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
            [d writeToFile:[NSString stringWithFormat:@"%s/Screenshot %d.png", v[1], i] atomically:NO];
        }
        if (c == 1) {
            for (NSURL *u in [NSPasteboard.generalPasteboard readObjectsForClasses:@[NSURL.class] options:nil]) puts(u.path.UTF8String);
            NSRect r = NSScreen.mainScreen.visibleFrame; fprintf(stderr, "%.0f %.0f\n", r.origin.x, NSMaxY(NSScreen.mainScreen.frame) - r.origin.y);
        }
    }
}
M
clang -fobjc-arc -framework Cocoa "$t/desk.m" -o "$t/desk" || exit 1
n=0
shoot() { n=$((n + 1)); screencapture -x "$t/s.png" && sips -Z 1000 -s format jpeg -s formatOptions 60 "$t/s.png" --out "$t/s.jpg" >/dev/null && base64 -i "$t/s.jpg" | tr -d '\n' | fold -w 4000 | sed "s/^/MAC$n /"; echo; }
"$1" --data "$t/data" --watch "$t/shots" > "$t/log" 2>&1 & app=$!
for _ in $(seq 40); do grep -q ready "$t/log" && break; sleep 0.25; done
sleep 1; "$t/desk" 700 100; "$t/desk" "$t/new"; mv "$t/new"/*.png "$t/shots/"
sleep 3.5; shoot
sleep 7.5; shoot
check "five results" '[ "$(ls "$t/data/results" | wc -l)" -eq 5 ]'
"$t/desk" > "$t/clip" 2> "$t/where"; cat "$t/clip"
check "all of them on the clipboard" '[ "$(grep -c results "$t/clip")" -eq 5 ]'
# The cell's window is 460 by 540 and sits in the bottom left corner of what is free of the screen.
read -r x y < "$t/where"; echo "corner $x $y"
"$t/desk" $((x + 175)) $((y - 264)); sleep 1.2; shoot
"$t/desk" $((x + 390)) $((y - 264)); sleep 0.6; shoot
"$t/desk" 700 100; sleep 1
check "still running" 'kill -0 $app'
cat "$t/log"
exit $bad
