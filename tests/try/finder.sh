#!/bin/bash
# An experiment: does Finder load an extension signed with our own certificate, and is its line at the top level?
set -u
t=$(mktemp -d); cd "$t"; here=$OLDPWD; kind=$1; sw_vers -productVersion
id=app.macrophage.try$kind
cat > e.m <<'M'
#import <Cocoa/Cocoa.h>
#import <FinderSync/FinderSync.h>
@interface S : FIFinderSync @end
@implementation S
- (instancetype)init { if ((self = [super init])) { FIFinderSyncController.defaultController.directoryURLs = [NSSet setWithObject:[NSURL fileURLWithPath:@"/"]]; NSLog(@"MGTRY loaded"); } return self; }
- (NSMenu *)menuForMenuKind:(FIMenuKind)k { NSLog(@"MGTRY menu %ld for %@", (long)k, FIFinderSyncController.defaultController.selectedItemURLs); NSMenu *m = [[NSMenu alloc] initWithTitle:@""]; [m addItemWithTitle:@"Shrink with macrophage" action:@selector(go:) keyEquivalent:@""]; return m; }
- (void)go:(id)x { NSLog(@"MGTRY picked"); }
@end
M
cat > h.m <<'M'
#import <Cocoa/Cocoa.h>
int main(int c, char **v) { @autoreleasepool { CGPoint p = CGPointMake(atof(v[1]), atof(v[2])); bool right = c > 3;
    CGEventPost(kCGHIDEventTap, CGEventCreateMouseEvent(NULL, kCGEventMouseMoved, p, 0)); usleep(300000);
    CGEventPost(kCGHIDEventTap, CGEventCreateMouseEvent(NULL, right ? kCGEventRightMouseDown : kCGEventLeftMouseDown, p, right)); usleep(100000);
    CGEventPost(kCGHIDEventTap, CGEventCreateMouseEvent(NULL, right ? kCGEventRightMouseUp : kCGEventLeftMouseUp, p, right)); } }
M
A=T$kind.app/Contents; X=$A/PlugIns/S.appex/Contents; mkdir -p $A/MacOS $X/MacOS
echo '#import <Cocoa/Cocoa.h>
int main(void) { [NSApplication sharedApplication]; [NSApp run]; }' > a.m
clang -fobjc-arc -framework Cocoa a.m -o $A/MacOS/T
clang -fobjc-arc -fapplication-extension -framework Cocoa -framework FinderSync -e _NSExtensionMain e.m -o $X/MacOS/S || exit 1
clang -fobjc-arc -framework Cocoa h.m -o h
p() { printf '<?xml version="1.0" encoding="UTF-8"?><!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd"><plist version="1.0"><dict>%s</dict></plist>' "$1"; }
k() { printf '<key>%s</key><string>%s</string>' "$1" "$2"; }
p "$(k CFBundleIdentifier $id)$(k CFBundleExecutable T)$(k CFBundleName T$kind)$(k CFBundlePackageType APPL)$(k CFBundleShortVersionString 1)$(k CFBundleVersion 1)$(k LSMinimumSystemVersion 15.0)<key>LSUIElement</key><true/>" > $A/Info.plist
p "$(k CFBundleIdentifier $id.sync)$(k CFBundleExecutable S)$(k CFBundleName S)$(k CFBundleDisplayName macrophage)$(k CFBundlePackageType 'XPC!')$(k CFBundleShortVersionString 1)$(k CFBundleVersion 1)$(k LSMinimumSystemVersion 15.0)<key>LSUIElement</key><true/><key>NSExtension</key><dict>$(k NSExtensionPointIdentifier com.apple.FinderSync)$(k NSExtensionPrincipalClass S)<key>NSExtensionAttributes</key><dict/></dict>" > $X/Info.plist
p "<key>com.apple.security.app-sandbox</key><true/>" > ent
who=-; extra=()
if [ $kind = own ]; then
    "$here/tools/make-keys.sh" --local; kc=$t/k.keychain-db
    security create-keychain -p x $kc; security unlock-keychain -p x $kc
    security import "$HOME/Library/Application Support/Macrophage keys/certificate.p12" -k $kc -P macrophage -T /usr/bin/codesign >/dev/null
    security set-key-partition-list -S apple-tool:,apple: -s -k x $kc >/dev/null
    security list-keychains -d user -s $kc ~/Library/Keychains/login.keychain-db; who=Macrophage; extra=(--keychain $kc)
fi
codesign --force --sign $who ${extra[@]+"${extra[@]}"} --entitlements ent T$kind.app/Contents/PlugIns/S.appex && codesign --force --sign $who ${extra[@]+"${extra[@]}"} T$kind.app || exit 1
mkdir -p ~/Applications ~/trypics; cp -R T$kind.app ~/Applications/; for i in a b c; do cp /System/Library/CoreServices/DefaultDesktop.heic ~/trypics/$i.heic 2>/dev/null || screencapture -x ~/trypics/$i.png; done
n=0; shoot() { n=$((n+1)); screencapture -x s.png; sips -Z 1000 -s format jpeg -s formatOptions 55 s.png --out s.jpg >/dev/null; base64 -i s.jpg | tr -d '\n' | fold -w 4000 | sed "s/^/PIC$kind$n /"; echo; }
state() { echo "== $1"; pluginkit -m -v -i $id.sync; pgrep -fl "T$kind.app.*appex" || echo "not running"; }
open -g ~/Applications/T$kind.app; sleep 6; state "opened once"
killall Finder; sleep 4; open ~/trypics; sleep 5; state "after Finder starts again"
pluginkit -e use -i $id.sync; echo "use: $?"; sleep 2; killall Finder; sleep 4; open ~/trypics; sleep 5; state "after the app switches it on"
osascript -e 'tell application "Finder" to set bounds of front window to {100,100,800,600}' -e 'tell application "Finder" to set current view of front window to list view'; sleep 2
./h 450 185; sleep 1; ./h 450 185 r; sleep 3; shoot
/usr/bin/log show --last 3m --style compact --predicate 'eventMessage CONTAINS "MGTRY" OR (eventMessage CONTAINS "macrophage.try" AND (messageType == error OR messageType == fault))' | cut -c1-260 | tail -25
