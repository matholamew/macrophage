// Presses on the finished picture while its card is still growing, and on several that hang side by side.
// Shows no window, but puts something on the clipboard.
// clang -fobjc-arc -framework Cocoa -framework Metal -framework QuartzCore -framework Carbon -framework ImageIO -framework ServiceManagement -Wl,-undefined,dynamic_lookup tests/grab_mac.m -o /tmp/grab && /tmp/grab
#include "../cell_mac.m"

static int g_moves, g_drags, g_bad;
@interface TestWindow : NSWindow
@end
@implementation TestWindow
- (void)performWindowDragWithEvent:(NSEvent *)e { g_moves++; }
@end
@interface TestTouch : MGTouch
@end
@implementation TestTouch
- (NSDraggingSession *)beginDraggingSessionWithItems:(NSArray<NSDraggingItem *> *)i event:(NSEvent *)e source:(id<NSDraggingSource>)s { g_drags++; return nil; }
@end

static TestWindow *w;
static TestTouch *t;
static NSEvent *at(NSEventType k, CGFloat x, CGFloat y) {
    return [NSEvent mouseEventWithType:k location:NSMakePoint(x, 400 - y) modifierFlags:0 timestamp:0 windowNumber:w.windowNumber context:nil eventNumber:0 clickCount:1 pressure:1];
}
static void small(void) { t.card = NSMakeRect(80, 200, 74, 50); t.result = NSMakeRect(81, 201, 72, 48); t.buttons = NSZeroRect; }
static void grown(void) { t.card = NSMakeRect(8, 200, 284, 190); t.result = NSMakeRect(16, 208, 268, 120); t.buttons = NSMakeRect(16, 352, 268, 28); }
static void check(const char *what, int moves, int drags, NSString *posted) {
    NSString *got = [g_events componentsJoinedByString:@","] ?: @"";
    bool ok = g_moves == moves && g_drags == drags && [got isEqualToString:posted];
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) { printf("      moves %d, drags %d, sent \"%s\"\n", g_moves, g_drags, got.UTF8String); g_bad++; }
    g_moves = g_drags = 0;
    [g_events removeAllObjects];
}

int main(void) {
    @autoreleasepool {
        w = [[TestWindow alloc] initWithContentRect:NSMakeRect(0, 0, 300, 400) styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:YES];
        t = [[TestTouch alloc] initWithFrame:NSMakeRect(0, 0, 300, 400)];
        w.contentView = t;
        NSString *path = [NSTemporaryDirectory() stringByAppendingPathComponent:@"grab-test.txt"];
        [@"x" writeToFile:path atomically:YES encoding:NSUTF8StringEncoding error:nil];
        g_result = path;

        small(); [t mouseDown:at(NSEventTypeLeftMouseDown, 100, 203)];
        grown(); t.result = NSMakeRect(16, 230, 268, 98);
        [t mouseDragged:at(NSEventTypeLeftMouseDragged, 120, 203)]; [t mouseDragged:at(NSEventTypeLeftMouseDragged, 140, 203)];
        check("the picture moves away from the pointer while it grows", 0, 1, @"");

        small(); [t mouseDown:at(NSEventTypeLeftMouseDown, 100, 240)];
        grown(); t.buttons = NSMakeRect(16, 230, 268, 28);
        [t mouseDragged:at(NSEventTypeLeftMouseDragged, 120, 240)];
        check("a button appears under the pointer after the press", 0, 1, @"");

        grown(); [t mouseDown:at(NSEventTypeLeftMouseDown, 12, 340)]; [t mouseDragged:at(NSEventTypeLeftMouseDragged, 40, 340)];
        check("the edge of the card is the picture too", 0, 1, @"");

        [t mouseDown:at(NSEventTypeLeftMouseDown, 100, 360)]; check("a button waits until it is let go", 0, 0, @"");
        [t mouseDragged:at(NSEventTypeLeftMouseDragged, 102, 361)]; [t mouseUp:at(NSEventTypeLeftMouseUp, 102, 361)];
        check("and then it counts", 0, 0, @"tap");

        [t mouseDown:at(NSEventTypeLeftMouseDown, 100, 360)]; [t mouseDragged:at(NSEventTypeLeftMouseDragged, 140, 300)]; [t mouseUp:at(NSEventTypeLeftMouseUp, 140, 300)];
        check("a drag that begins on a button takes the picture", 0, 1, @"");

        small(); [t mouseDown:at(NSEventTypeLeftMouseDown, 100, 203)]; grown(); [t mouseUp:at(NSEventTypeLeftMouseUp, 100, 203)];
        check("a quick click on the small picture puts it away", 0, 0, @"dismiss");

        [t mouseDown:at(NSEventTypeLeftMouseDown, 100, 260)]; [t mouseUp:at(NSEventTypeLeftMouseUp, 101, 260)];
        check("a click on the picture puts it away", 0, 0, @"dismiss");

        [t mouseDown:at(NSEventTypeLeftMouseDown, 12, 340)]; [t mouseUp:at(NSEventTypeLeftMouseUp, 12, 340)];
        check("a click on the edge does nothing", 0, 0, @"");

        [t mouseDown:at(NSEventTypeLeftMouseDown, 100, 100)];
        check("the cell itself still moves", 1, 0, @"");

        // Three places: the file, one that is gone, and "+5".
        NSString *lost = @"/nowhere/b.png";
        NSMutableData *row = [NSMutableData dataWithData:[path dataUsingEncoding:NSUTF8StringEncoding]];
        [row appendBytes:"\0" length:1]; [row appendData:[lost dataUsingEncoding:NSUTF8StringEncoding]];
        int32_t copied = mg_copy(row.bytes, row.length);
        NSArray<NSURL *> *there = files_on(NSPasteboard.generalPasteboard);
        bool all = copied == 0 && there.count == 2 && [there[0].path.lastPathComponent isEqual:@"grab-test.txt"] && [there[1].path isEqual:lost] && mg_ours();
        printf("%s  several files are copied at once\n", all ? "ok  " : "FAIL"); g_bad += !all;
        [row appendBytes:"\0" length:1]; mg_row(row.bytes, row.length);
        t.card = NSMakeRect(8, 200, 284, 100); t.result = t.buttons = NSZeroRect; t.strip = NSMakeRect(0, 210, 300, 64);
        g_result = lost;
        [t mouseDown:at(NSEventTypeLeftMouseDown, 50, 240)]; [t mouseDragged:at(NSEventTypeLeftMouseDragged, 150, 240)];
        check("a drag takes the one it began on, not the one on show", 0, 1, @"");
        [t mouseDown:at(NSEventTypeLeftMouseDown, 150, 240)]; [t mouseUp:at(NSEventTypeLeftMouseUp, 150, 240)];
        check("a click on one in the row does nothing", 0, 0, @"");
        [t mouseDown:at(NSEventTypeLeftMouseDown, 150, 240)]; [t mouseDragged:at(NSEventTypeLeftMouseDragged, 180, 240)];
        check("one that is gone can't be dragged", 0, 0, @"gone");
        [t mouseDown:at(NSEventTypeLeftMouseDown, 250, 240)]; [t mouseDragged:at(NSEventTypeLeftMouseDragged, 280, 240)];
        check("the rest can't be dragged", 0, 0, @"");
        [t mouseDown:at(NSEventTypeLeftMouseDown, 250, 240)]; [t mouseUp:at(NSEventTypeLeftMouseUp, 250, 240)];
        check("but it can be clicked", 0, 0, @"tap");

        [NSFileManager.defaultManager removeItemAtPath:path error:nil];
    }
    return g_bad ? 1 : 0;
}
