// "Shrink with macrophage" at the top level of Finder's menu, for pictures. Finder loads this by itself once
// macrophage has switched it on, and keeps it in a sandbox: it cannot open the files. It only leaves their names
// for macrophage, and starts it when it is not running. The other half is `taken_in` in cell_mac.m.
#import <Cocoa/Cocoa.h>
#import <FinderSync/FinderSync.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

@interface MGFinder : FIFinderSync
@end
@implementation MGFinder
- (instancetype)init {
    if ((self = [super init])) FIFinderSyncController.defaultController.directoryURLs = [NSSet setWithObject:[NSURL fileURLWithPath:@"/" isDirectory:YES]];
    return self;
}
// The chosen files, when every one is a picture.
static NSArray<NSString *> *pictures(void) {
    NSMutableArray *all = [NSMutableArray new];
    for (NSURL *f in FIFinderSyncController.defaultController.selectedItemURLs) {
        if (f.hasDirectoryPath || ![[UTType typeWithFilenameExtension:f.pathExtension] conformsToType:UTTypeImage]) return nil;
        [all addObject:f.path];
    }
    return all.count ? all : nil;
}
- (NSMenu *)menuForMenuKind:(FIMenuKind)kind {
    if (kind != FIMenuKindContextualMenuForItems || !pictures()) return nil;
    NSMenu *m = [[NSMenu alloc] initWithTitle:@""];
    NSMenuItem *i = [m addItemWithTitle:@"Shrink with macrophage" action:@selector(shrink:) keyEquivalent:@""];
    i.image = [NSBundle.mainBundle imageForResource:@"cell"];
    i.image.size = NSMakeSize(16, 16);
    return m;
}
- (void)shrink:(id)sender {
    NSArray<NSString *> *all = pictures();
    if (!all) return;
    NSPasteboard *b = [NSPasteboard pasteboardWithName:@"app.macrophage.mac.finder"];
    [b clearContents];
    [b setPropertyList:@{ @"at": @(NSDate.date.timeIntervalSince1970), @"files": all } forType:@"app.macrophage.files"];
    [NSDistributedNotificationCenter.defaultCenter postNotificationName:@"app.macrophage.mac.finder" object:nil userInfo:nil deliverImmediately:YES];
    if ([NSRunningApplication runningApplicationsWithBundleIdentifier:@"app.macrophage.mac"].count) return;
    // .../Macrophage.app/Contents/PlugIns/finder.appex
    NSURL *app = NSBundle.mainBundle.bundleURL.URLByDeletingLastPathComponent.URLByDeletingLastPathComponent.URLByDeletingLastPathComponent;
    NSWorkspaceOpenConfiguration *how = [NSWorkspaceOpenConfiguration configuration];
    how.activates = NO; how.addsToRecentItems = NO;
    [NSWorkspace.sharedWorkspace openApplicationAtURL:app configuration:how completionHandler:nil];
}
@end
