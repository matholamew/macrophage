// The Mac-only part: draws the cell into Blood's own window, takes dropped files, lets a finished
// file be dragged out, and holds the menu bar icon, the shortcut key and the two things that wake
// the app: a change in the screenshot folder and a picture being dragged. Everything else is Blood.
#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>
#import <ImageIO/ImageIO.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#import <ServiceManagement/ServiceManagement.h>
#include <pthread.h>
#include <stdatomic.h>
#include <sys/stat.h>
#include <sys/xattr.h>

typedef void (*PostPass)(void *ctx, void *device, void *cmd, void *target, uint32_t w, uint32_t h, float scale);
extern void *blood_mac_nswindow(uint64_t host);
extern void blood_mac_set_post_pass(uint64_t host, PostPass fn, void *ctx);

typedef struct { float x, y, half, dissolve, time, picture; } Food;

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static uint8_t g_frame[64], g_params[256];
static size_t g_frame_n, g_params_n;
static Food g_food;
static id<MTLDevice> g_device;
static id<MTLRenderPipelineState> g_cell, g_meal;
static id<MTLTexture> g_pics[3];
static NSString *g_error, *g_result;
static NSArray<NSString *> *g_row;       // the finished pictures that hang side by side, and "" for "+5"
static NSMutableArray<NSString *> *g_events;
static _Atomic uint64_t g_frames;

static NSString *str(const uint8_t *p, size_t n) { return [[NSString alloc] initWithBytes:p length:n encoding:NSUTF8StringEncoding] ?: @""; }
static int32_t fail(NSString *why) { g_error = why; return -1; }
static int64_t give(NSString *s, uint8_t *out, size_t cap) {
    NSData *d = [(s ?: @"") dataUsingEncoding:NSUTF8StringEncoding];
    size_t n = MIN(cap, d.length);
    memcpy(out, d.bytes, n);
    return (int64_t)n;
}

// Leaves a line for Blood and ends its wait. All of this happens on the main thread.
static bool g_woken;
static void post(NSString *e) {
    if (!g_events) g_events = [NSMutableArray new];
    [g_events addObject:e];
    if (g_woken) return;
    g_woken = true;
    [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:0 context:nil subtype:0 data1:0 data2:0] atStart:NO];
}

// The picture being eaten: it breaks up along a noise pattern with an enzyme-red edge.
static NSString *const kMeal = @
"#include <metal_stdlib>\n"
"using namespace metal;\n"
"struct F { float x, y, half_, dissolve, time, picture; };\n"
"struct V { float4 at [[position]]; float2 q; };\n"
"static float hs(float2 q) { return fract(sin(dot(q, float2(127.1, 311.7))) * 43758.5453); }\n"
"static float ns(float2 q) { float2 i = floor(q), f = fract(q); f = f * f * (3.0 - 2.0 * f);\n"
"  return mix(mix(hs(i), hs(i + float2(1, 0)), f.x), mix(hs(i + float2(0, 1)), hs(i + float2(1, 1)), f.x), f.y); }\n"
"vertex V meal_vs(uint id [[vertex_id]], constant F &f [[buffer(0)]], constant float4 &view [[buffer(1)]]) {\n"
"  float2 a = float2(id & 1, id >> 1); float w = f.dissolve * 0.5 * sin(f.time * 5.0);\n"
"  float2 e = (a - 0.5) * 2.0 * f.half_ * view.zw; e = float2(e.x * cos(w) - e.y * sin(w), e.x * sin(w) + e.y * cos(w));\n"
"  float2 k = (float2(f.x, f.y) + e) / view.xy * 2.0 - 1.0; V o; o.at = float4(k.x, -k.y, 0, 1); o.q = a; return o; }\n"
"fragment float4 meal_fs(V v [[stage_in]], constant F &f [[buffer(0)]], texture2d<float> pic [[texture(0)]]) {\n"
"  constexpr sampler s(filter::linear, address::clamp_to_edge); float2 q = v.q;\n"
"  float4 x = pic.sample(s, q + f.dissolve * 0.06 * float2(sin(q.y * 14.0 + f.time * 4.0), cos(q.x * 14.0 + f.time * 4.0)));\n"
"  float n = ns(q * 7.0) * 0.65 + ns(q * 19.0) * 0.35, z = f.dissolve * 1.15 - 0.08;\n"
"  float g = f.dissolve > 0.001 ? 1.0 - smoothstep(z + 0.03, z + 0.16, n) : 0.0;\n"
"  x.rgb = mix(x.rgb, float3(0.83, 0.12, 0.42) * x.a, g); return x * smoothstep(z, z + 0.05, n); }\n";

static id<MTLRenderPipelineState> pipeline(NSString *src, NSString *vs, NSString *fs) {
    NSError *err = nil;
    MTLCompileOptions *opts = [MTLCompileOptions new];
    if (@available(macOS 15.0, *)) opts.mathMode = MTLMathModeSafe;
    id<MTLLibrary> lib = [g_device newLibraryWithSource:src options:opts error:&err];
    if (!lib) { fail([NSString stringWithFormat:@"%@: %@", fs, err.localizedDescription]); return nil; }
    MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
    d.vertexFunction = [lib newFunctionWithName:vs];
    d.fragmentFunction = [lib newFunctionWithName:fs];
    MTLRenderPipelineColorAttachmentDescriptor *c = d.colorAttachments[0];
    c.pixelFormat = MTLPixelFormatBGRA8Unorm;
    c.blendingEnabled = YES;
    c.sourceRGBBlendFactor = c.sourceAlphaBlendFactor = MTLBlendFactorOne;
    c.destinationRGBBlendFactor = c.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    id<MTLRenderPipelineState> p = [g_device newRenderPipelineStateWithDescriptor:d error:&err];
    if (!p) fail([NSString stringWithFormat:@"%@: %@", fs, err.localizedDescription]);
    return p;
}

// Runs on Blood's drawing thread, after Blood has drawn its own part of the frame.
static void draw(void *ctx, void *device, void *cmd, void *target, uint32_t w, uint32_t h, float scale) {
    (void)ctx; (void)device; (void)scale;
    id<MTLTexture> tex = (__bridge id<MTLTexture>)target;
    // Same pixels seen without the sRGB curve, so the soft edges blend the way the shader was drawn.
    id<MTLTexture> flat = tex.pixelFormat == MTLPixelFormatBGRA8Unorm ? tex : [tex newTextureViewWithPixelFormat:MTLPixelFormatBGRA8Unorm];
    if (!flat) return;
    MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture = flat;
    pass.colorAttachments[0].loadAction = MTLLoadActionLoad;
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLRenderCommandEncoder> enc = [(__bridge id<MTLCommandBuffer>)cmd renderCommandEncoderWithDescriptor:pass];
    if (!enc) return;
    pthread_mutex_lock(&g_mu);
    int slot = (int)g_food.picture;
    id<MTLTexture> pic = slot > 0 && slot < 3 ? g_pics[slot] : nil;
    if (pic) {
        float big = MAX(pic.width, pic.height), view[4] = { w, h, pic.width / big, pic.height / big };
        [enc setRenderPipelineState:g_meal];
        [enc setVertexBytes:&g_food length:sizeof g_food atIndex:0];
        [enc setVertexBytes:view length:sizeof view atIndex:1];
        [enc setFragmentBytes:&g_food length:sizeof g_food atIndex:0];
        [enc setFragmentTexture:pic atIndex:0];
        [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
    }
    if (g_frame_n && g_params_n) {
        [enc setRenderPipelineState:g_cell];
        [enc setFragmentBytes:g_frame length:g_frame_n atIndex:0];
        [enc setFragmentBytes:g_params length:g_params_n atIndex:1];
        [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    }
    pthread_mutex_unlock(&g_mu);
    [enc endEncoding];
    atomic_fetch_add(&g_frames, 1);
}

@interface MGTouch : NSView <NSDraggingSource>
@property NSRect cell, result, buttons, card, strip;
// The file that was taken hold of. In a row it is settled when the button goes down, like the rest.
@property (copy) NSString *path;
@property NSPoint down;
// The press began on the finished picture's card. The card moves and grows under a still pointer,
// so what was grabbed is settled once, when the button goes down. All of the card can be dragged
// out, and a button counts only when it is let go without having moved.
@property BOOL held, tap, pic;
@end

@implementation MGTouch
- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent *)e { return YES; }
- (NSPoint)at:(NSPoint)p { return [self convertPoint:p fromView:nil]; }
static NSArray<NSURL *> *files_on(NSPasteboard *b) {
    return [b readObjectsForClasses:@[NSURL.class] options:@{ NSPasteboardURLReadingFileURLsOnlyKey: @YES }] ?: @[];
}
// Which place in the row this is, counting from 1.
- (int32_t)place:(NSPoint)p {
    if (!g_row.count || !NSPointInRect(p, self.strip)) return 0;
    return 1 + (int32_t)((p.x - self.strip.origin.x) / self.strip.size.width * g_row.count);
}
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)d { return [self draggingUpdated:d]; }
- (NSDragOperation)draggingUpdated:(id<NSDraggingInfo>)d {
    if (d.draggingSource == self || !files_on(d.draggingPasteboard).count) return NSDragOperationNone;
    NSPoint p = [self at:d.draggingLocation];
    post([NSString stringWithFormat:@"over %d %d", (int)p.x, (int)p.y]);
    return NSDragOperationCopy;
}
- (void)draggingExited:(id<NSDraggingInfo>)d { post(@"out"); }
- (BOOL)performDragOperation:(id<NSDraggingInfo>)d {
    NSArray<NSURL *> *files = files_on(d.draggingPasteboard);
    NSPoint p = [self at:d.draggingLocation];
    for (NSURL *f in files) post([NSString stringWithFormat:@"drop %d %d %@", MAX(0, (int)p.x), MAX(0, (int)p.y), f.path]);
    if (files.count) post(@"all");
    return files.count > 0;
}
- (void)rightMouseDown:(NSEvent *)e { post(@"options"); }
- (void)mouseDown:(NSEvent *)e {
    self.held = NO;
    if (e.modifierFlags & NSEventModifierFlagControl) { post(@"options"); return; }
    self.down = [self at:e.locationInWindow];
    int32_t k = [self place:self.down];
    NSString *one = k > 0 && k <= (int32_t)g_row.count ? g_row[k - 1] : nil;
    self.path = one ? one : g_result;
    self.tap = NSPointInRect(self.down, self.buttons) || (one && !one.length);
    self.pic = !self.tap && !one && g_result && NSPointInRect(self.down, self.result);
    self.held = self.tap || self.pic || (g_result && NSPointInRect(self.down, self.card));
    if (!self.held) [self.window performWindowDragWithEvent:e];
}
// A click on the finished picture, without dragging it anywhere, puts it away.
- (void)mouseUp:(NSEvent *)e {
    if (self.held && self.tap) post(@"tap");
    else if (self.held && self.pic && g_result && e.clickCount == 1) post(@"dismiss");
    self.held = NO;
}
- (void)mouseDragged:(NSEvent *)e {
    NSPoint now = [self at:e.locationInWindow];
    // A hand that shakes a little while clicking is not dragging.
    if (!self.held || !self.path.length || hypot(now.x - self.down.x, now.y - self.down.y) < 4) return;
    self.held = NO;
    // Another app may change or delete the result at any time: read it whole before decoding it.
    NSData *bytes = [NSData dataWithContentsOfFile:self.path];
    if (!bytes) { post(@"gone"); return; }
    // A relative URL puts nothing on the pasteboard, and AppKit then throws.
    NSDraggingItem *item = [[NSDraggingItem alloc] initWithPasteboardWriter:[NSURL fileURLWithPath:self.path].absoluteURL];
    NSImage *icon = [[NSImage alloc] initWithData:bytes] ?: [NSWorkspace.sharedWorkspace iconForFile:self.path];
    // A picture cut off after its first bytes has no size, and a drag image must have one.
    if (icon.size.width <= 0 || icon.size.height <= 0) icon = [NSWorkspace.sharedWorkspace iconForFile:self.path];
    CGFloat big = MAX(MAX(icon.size.width, icon.size.height), 1), w = icon.size.width / big * 90, h = icon.size.height / big * 90;
    NSPoint p = [self at:e.locationInWindow];
    [item setDraggingFrame:NSMakeRect(p.x - w / 2, p.y - h / 2, w, h) contents:icon];
    [self beginDraggingSessionWithItems:@[item] event:e source:self];
}
- (NSDragOperation)draggingSession:(NSDraggingSession *)s sourceOperationMaskForDraggingContext:(NSDraggingContext)c {
    return NSDragOperationCopy;
}
- (void)draggingSession:(NSDraggingSession *)s endedAtPoint:(NSPoint)p operation:(NSDragOperation)op {
    post(op == NSDragOperationNone ? @"back" : [@"taken " stringByAppendingString:self.path ?: @""]);
}
@end

static MGTouch *g_touch;

// "Shrink with macrophage" in Finder's menu is an extension, mac/finder.m. It leaves the names of the files on a
// clipboard of its own, and calls. An app that it had to start finds them there.
static NSString *const kFinder = @"app.macrophage.mac.finder";
static void taken_in(void) {
    NSPasteboard *b = [NSPasteboard pasteboardWithName:kFinder];
    NSDictionary *d = [b propertyListForType:@"app.macrophage.files"];
    if (![d isKindOfClass:NSDictionary.class]) return;
    [b clearContents];
    NSNumber *at = d[@"at"]; NSArray *files = d[@"files"];
    // Left behind by a start that came to nothing.
    if (![at isKindOfClass:NSNumber.class] || ![files isKindOfClass:NSArray.class] || fabs(NSDate.date.timeIntervalSince1970 - at.doubleValue) > 60) return;
    for (NSString *f in files) if ([f isKindOfClass:NSString.class]) post([@"feed " stringByAppendingString:f]);
    if (files.count) post(@"fed");
}
// Runs macOS's own tool for extensions, and gives back what it says.
static NSString *pluginkit(NSArray<NSString *> *args) {
    NSTask *t = [NSTask new];
    NSPipe *out = [NSPipe pipe];
    t.executableURL = [NSURL fileURLWithPath:@"/usr/bin/pluginkit"];
    t.arguments = args; t.standardOutput = out; t.standardError = NSFileHandle.fileHandleWithNullDevice;
    if (![t launchAndReturnError:nil]) return @"";
    NSData *d = [out.fileHandleForReading readDataToEndOfFile];
    [t waitUntilExit];
    return [[NSString alloc] initWithData:d encoding:NSUTF8StringEncoding] ?: @"";
}
// macOS leaves such an extension off. macrophage switches it on once; after that, whoever switches it off in
// System Settings is not overruled, only by choosing it again here (`on` is 2 then). After an update Finder can go on with
// the one that is gone, so it is switched off and on for it. That tool can take a while, so the answer comes later, as
// "offer N".
int32_t mg_offer(int32_t on) {
    static id calls;
    static dispatch_queue_t line;
    if (!calls) {
        calls = [NSDistributedNotificationCenter.defaultCenter addObserverForName:kFinder object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *n) { (void)n; taken_in(); }];
        line = dispatch_queue_create("app.macrophage.finder", DISPATCH_QUEUE_SERIAL);
        taken_in();
    }
    NSString *mine = [NSBundle.mainBundle.builtInPlugInsPath stringByAppendingPathComponent:@"finder.appex"];
    // Opened straight from the downloads, macOS runs a copy in a place that will be gone.
    if ([mine containsString:@"/AppTranslocation/"] || ![NSFileManager.defaultManager fileExistsAtPath:mine]) return 3;
    dispatch_async(line, ^{
        NSUserDefaults *notes = NSUserDefaults.standardUserDefaults;
        struct stat is = { 0 };
        stat([mine stringByAppendingPathComponent:@"Contents/MacOS/finder"].fileSystemRepresentation, &is);
        NSString *this = [NSString stringWithFormat:@"%llu %ld", (unsigned long long)is.st_ino, (long)is.st_mtimespec.tv_sec], *known = [notes stringForKey:@"finder"];
        if (![pluginkit(@[@"-m", @"-v", @"-i", kFinder]) containsString:mine]) pluginkit(@[@"-a", mine]);
        if (!on) { pluginkit(@[@"-e", @"ignore", @"-i", kFinder]); [notes removeObjectForKey:@"finder"]; }
        bool there = on && [pluginkit(@[@"-m", @"-i", kFinder]) hasPrefix:@"+"];
        if (on && (on == 2 || !known || (there && ![known isEqualToString:this]))) {
            if (there) { pluginkit(@[@"-e", @"ignore", @"-i", kFinder]); usleep(500000); }
            pluginkit(@[@"-e", @"use", @"-i", kFinder]);
            there = [pluginkit(@[@"-m", @"-i", kFinder]) hasPrefix:@"+"];
        }
        // Only once it worked: macOS may refuse a copy that was just downloaded, and take the next version.
        if (there) [notes setObject:this forKey:@"finder"];
        dispatch_async(dispatch_get_main_queue(), ^{ post(there ? @"offer 1" : @"offer 0"); });
    });
    return on ? 1 : 0;
}
// Opening the app again never starts a second one here.
int32_t mg_hand(const uint8_t *p, size_t n) { (void)p; (void)n; return 0; }

// The menu bar icon. Blood sends the lines of the menu; a click goes back as "menu ID".
@interface MGMenu : NSObject
@end
@implementation MGMenu
- (void)pick:(NSMenuItem *)i { post([@"menu " stringByAppendingString:i.representedObject]); }
@end
static MGMenu *g_picker;
static NSStatusItem *g_item;

static NSImage *icon(void) {
    NSImage *i = [NSImage imageWithSize:NSMakeSize(18, 18) flipped:NO drawingHandler:^BOOL(NSRect r) {
        NSBezierPath *p = [NSBezierPath bezierPath];
        for (int k = 0; k <= 72; k++) {
            double a = k * M_PI / 36, d = 6.7 + 0.9 * sin(a * 5) + 0.5 * sin(a * 3 + 1);
            NSPoint q = NSMakePoint(9 + d * cos(a), 9 + d * sin(a));
            if (k) [p lineToPoint:q]; else [p moveToPoint:q];
        }
        [p closePath];
        [p appendBezierPathWithOvalInRect:NSMakeRect(5.6, 6.6, 5.6, 4.6)];
        [p appendBezierPathWithOvalInRect:NSMakeRect(11.4, 11, 1.8, 1.8)];
        p.windingRule = NSWindingRuleEvenOdd;
        [NSColor.blackColor setFill];
        [p fill];
        return YES;
    }];
    i.template = YES;
    i.accessibilityDescription = @"macrophage";
    return i;
}

void mg_menu(const uint8_t *lines, size_t n) {
    @autoreleasepool {
        if (!g_item) {
            g_picker = [MGMenu new];
            g_item = [NSStatusBar.systemStatusBar statusItemWithLength:NSSquareStatusItemLength];
            g_item.button.image = icon();
        }
        NSMenu *m = [NSMenu new];
        m.autoenablesItems = NO;
        for (NSString *l in [str(lines, n) componentsSeparatedByString:@"\n"]) {
            if ([l isEqualToString:@"-"]) { [m addItem:NSMenuItem.separatorItem]; continue; }
            NSArray<NSString *> *w = [l componentsSeparatedByString:@"\t"];
            if (w.count != 3) continue;
            NSMenuItem *i = [[NSMenuItem alloc] initWithTitle:w[2] action:@selector(pick:) keyEquivalent:@""];
            i.target = g_picker;
            i.representedObject = w[0];
            i.state = [w[1] isEqualToString:@"1"] ? NSControlStateValueOn : NSControlStateValueOff;
            i.enabled = w[0].length > 0;
            if ([w[0] isEqualToString:@"options"]) { i.keyEquivalent = @"m"; i.keyEquivalentModifierMask = NSEventModifierFlagControl | NSEventModifierFlagOption; }
            [m addItem:i];
        }
        g_item.menu = m;
    }
}

// Control+Option+M from any app. This way of asking needs no permission.
static OSStatus hotkey(EventHandlerCallRef next, EventRef e, void *ctx) { (void)next; (void)e; (void)ctx; post(@"options"); return noErr; }

// While a picture is dragged in another app the cell comes out. Watching the mouse needs no
// permission; what is being dragged is only read once for each drag.
static id g_monitor;
static NSInteger g_drag_seen;
void mg_drags(int32_t on) {
    if (g_monitor) [NSEvent removeMonitor:g_monitor];
    g_monitor = nil;
    if (!on) return;
    g_drag_seen = [NSPasteboard pasteboardWithName:NSPasteboardNameDrag].changeCount;
    g_monitor = [NSEvent addGlobalMonitorForEventsMatchingMask:NSEventMaskLeftMouseDragged handler:^(NSEvent *e) {
        static NSTimeInterval last;
        if (e.timestamp - last < 0.05) return;
        last = e.timestamp;
        NSPasteboard *b = [NSPasteboard pasteboardWithName:NSPasteboardNameDrag];
        if (b.changeCount == g_drag_seen) return;
        g_drag_seen = b.changeCount;
        NSSet *known = [NSSet setWithArray:@[@"png", @"jpg", @"jpeg", @"webp", @"gif", @"bmp", @"tif", @"tiff", @"tga", @"qoi", @"heic", @"heif"]];
        for (NSURL *f in files_on(b)) if ([known containsObject:f.pathExtension.lowercaseString]) { post(@"drag"); return; }
    }];
}

int64_t mg_folder(uint8_t *out, size_t cap) {
    @autoreleasepool {
        CFPreferencesAppSynchronize(CFSTR("com.apple.screencapture"));
        id v = CFBridgingRelease(CFPreferencesCopyAppValue(CFSTR("location"), CFSTR("com.apple.screencapture")));
        NSString *p = [v isKindOfClass:NSString.class] && [v length] ? [v stringByExpandingTildeInPath].stringByStandardizingPath : [NSHomeDirectory() stringByAppendingPathComponent:@"Desktop"];
        return give(p, out, cap);
    }
}

int64_t mg_fonts(uint8_t *out, size_t cap) {
    @autoreleasepool { return give([NSBundle.mainBundle.resourcePath stringByAppendingPathComponent:@"fonts"], out, cap); }
}

static dispatch_source_t g_watch;
int32_t mg_watch(const uint8_t *p, size_t n) {
    if (g_watch) { dispatch_source_cancel(g_watch); g_watch = nil; }
    if (!n) return 0;
    @autoreleasepool {
        int fd = open(str(p, n).fileSystemRepresentation, O_EVTONLY | O_CLOEXEC);
        if (fd < 0) return -1;
        g_watch = dispatch_source_create(DISPATCH_SOURCE_TYPE_VNODE, (uintptr_t)fd, DISPATCH_VNODE_WRITE | DISPATCH_VNODE_DELETE | DISPATCH_VNODE_RENAME, dispatch_get_main_queue());
        dispatch_source_set_event_handler(g_watch, ^{ post(@"stir"); });
        dispatch_source_set_cancel_handler(g_watch, ^{ close(fd); });
        dispatch_resume(g_watch);
        return 0;
    }
}

// The Mac marks its own screenshots. Another app may have rewritten the file and lost the mark, so
// the usual name counts too. Older files that are only moved into the folder do not.
int32_t mg_shot(const uint8_t *p, size_t n) {
    @autoreleasepool {
        NSString *path = str(p, n);
        struct stat st;
        if (stat(path.fileSystemRepresentation, &st) || !S_ISREG(st.st_mode)) return 0;
        if (time(NULL) - st.st_birthtimespec.tv_sec > 300) return 0;
        if (getxattr(path.fileSystemRepresentation, "com.apple.metadata:kMDItemIsScreenCapture", NULL, 0, 0, 0) > 0) return 1;
        id name = CFBridgingRelease(CFPreferencesCopyAppValue(CFSTR("name"), CFSTR("com.apple.screencapture")));
        return [path.lastPathComponent hasPrefix:[name isKindOfClass:NSString.class] && [name length] ? name : @"Screenshot"];
    }
}

// Where each file went that this app put in the Trash, so that undo can bring it back.
static NSMutableDictionary<NSString *, NSURL *> *g_trashed;
int32_t mg_trash(const uint8_t *p, size_t n) {
    @autoreleasepool {
        NSString *path = str(p, n);
        NSURL *went = nil;
        if (![NSFileManager.defaultManager trashItemAtURL:[NSURL fileURLWithPath:path] resultingItemURL:&went error:nil]) return -1;
        if (!g_trashed) g_trashed = [NSMutableDictionary new];
        g_trashed[path] = went;
        return 0;
    }
}
int32_t mg_untrash(const uint8_t *p, size_t n) {
    @autoreleasepool {
        NSString *path = str(p, n);
        NSURL *at = g_trashed[path];
        if (!at) return [NSFileManager.defaultManager fileExistsAtPath:path] ? 0 : -1;
        [g_trashed removeObjectForKey:path];
        // Moving never overwrites: it fails if there is a new file under the old name.
        return [NSFileManager.defaultManager moveItemAtURL:at toURL:[NSURL fileURLWithPath:path] error:nil] ? 0 : -1;
    }
}

// The file for Finder and mail, the picture itself for everything else. Few apps can paste WebP,
// so a WebP comes with a PNG of the same picture.
static NSInteger g_copied = -1;           // the clipboard's count when this app last wrote to it
void mg_uncopy(void) {
    @autoreleasepool {
        NSPasteboard *b = NSPasteboard.generalPasteboard;
        if (b.changeCount == g_copied) [b clearContents];
    }
}

int32_t mg_ours(void) { @autoreleasepool { return NSPasteboard.generalPasteboard.changeCount == g_copied; } }

// Several at once go as files alone: that is what mail and messages paste them from.
static int32_t copy_files(NSArray<NSString *> *paths) {
    NSMutableArray<NSURL *> *all = [NSMutableArray new];
    for (NSString *f in paths) [all addObject:[NSURL fileURLWithPath:f].absoluteURL];
    NSPasteboard *b = NSPasteboard.generalPasteboard;
    [b clearContents];
    BOOL done = [b writeObjects:all];
    g_copied = b.changeCount;
    return done ? 0 : -1;
}

int32_t mg_copy(const uint8_t *p, size_t n) {
    @autoreleasepool {
        NSArray<NSString *> *several = [str(p, n) componentsSeparatedByString:[NSString stringWithFormat:@"%C", (unichar)0]];
        if (several.count > 1) return copy_files(several);
        NSString *path = str(p, n), *end = path.pathExtension.lowercaseString;
        NSData *bytes = [NSData dataWithContentsOfFile:path];
        if (!bytes) return -1;
        NSPasteboardItem *item = [NSPasteboardItem new];
        [item setString:[NSURL fileURLWithPath:path].absoluteString forType:NSPasteboardTypeFileURL];
        if ([end isEqualToString:@"png"]) [item setData:bytes forType:NSPasteboardTypePNG];
        else if ([end isEqualToString:@"jpg"]) [item setData:bytes forType:@"public.jpeg"];
        else {
            NSData *png = [[NSBitmapImageRep imageRepWithData:bytes] representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
            if (png) [item setData:png forType:NSPasteboardTypePNG];
            [item setData:bytes forType:@"org.webmproject.webp"];
        }
        NSPasteboard *b = NSPasteboard.generalPasteboard;
        [b clearContents];
        BOOL done = [b writeObjects:@[item]];
        g_copied = b.changeCount;
        return done ? 0 : -1;
    }
}

void mg_reveal(const uint8_t *p, size_t n) { @autoreleasepool { [NSWorkspace.sharedWorkspace activateFileViewerSelectingURLs:@[[NSURL fileURLWithPath:str(p, n)]]]; } }

void mg_choose(void) {
    @autoreleasepool {
        NSOpenPanel *o = [NSOpenPanel openPanel];
        o.canChooseFiles = NO;
        o.canChooseDirectories = o.canCreateDirectories = YES;
        o.prompt = @"Save results here";
        [NSApp activateIgnoringOtherApps:YES];
        [o beginWithCompletionHandler:^(NSModalResponse r) { if (r == NSModalResponseOK && o.URL.path) post([@"into " stringByAppendingString:o.URL.path]); }];
    }
}

void mg_open(const uint8_t *p, size_t n) {
    @autoreleasepool {
        NSURL *u = [NSURL fileURLWithPath:str(p, n) isDirectory:YES];
        [NSFileManager.defaultManager createDirectoryAtURL:u withIntermediateDirectories:YES attributes:nil error:nil];
        [NSWorkspace.sharedWorkspace openURL:u];
    }
}

int32_t mg_login(int32_t on) {
    @autoreleasepool {
        if (!NSBundle.mainBundle.bundleIdentifier) return 0;
        SMAppService *s = SMAppService.mainAppService;
        if (on == 1) [s registerAndReturnError:nil];
        if (on == 0) [s unregisterAndReturnError:nil];
        return s.status == SMAppServiceStatusEnabled;
    }
}

// Puts the window in its corner of the screen the pointer is on. If it was moved by hand and
// neither the corner nor the screen changed, it stays where it was put.
void mg_place(int32_t corner) {
    static int32_t had = -1;
    @autoreleasepool {
        NSWindow *w = g_touch.window;
        NSScreen *to = NSScreen.mainScreen;
        for (NSScreen *s in NSScreen.screens) if (NSPointInRect(NSEvent.mouseLocation, s.frame)) to = s;
        if (!w.visible) w.alphaValue = 0;
        if (corner == had && w.screen == to) return;
        had = corner;
        NSRect r = to.visibleFrame;
        NSSize z = w.frame.size;
        [w setFrameOrigin:NSMakePoint(corner & 1 ? NSMaxX(r) - z.width : NSMinX(r), corner & 2 ? NSMaxY(r) - z.height : NSMinY(r))];
    }
}

// Where the cell's window is, and the free part of its screen. The Mac counts from the bottom left.
int64_t mg_room(uint8_t *out, size_t cap) {
    @autoreleasepool {
        NSRect w = g_touch.window.frame, r = (g_touch.window.screen ?: NSScreen.mainScreen).visibleFrame;
        return give([NSString stringWithFormat:@"%d %d %d %d %d %d %d %d", (int)w.origin.x, (int)w.origin.y, (int)w.size.width, (int)w.size.height, (int)r.origin.x, (int)r.origin.y, (int)r.size.width, (int)r.size.height], out, cap);
    }
}

int32_t mg_attach(uint64_t host, const uint8_t *msl, size_t n) {
    @autoreleasepool {
        NSWindow *win = (__bridge NSWindow *)blood_mac_nswindow(host);
        if (!win.contentView) return fail(@"Blood gave no window");
        g_device = MTLCreateSystemDefaultDevice();
        g_cell = pipeline(str(msl, n), @"shader_vs", @"shader_fs_pm");
        g_meal = pipeline(kMeal, @"meal_vs", @"meal_fs");
        if (!g_cell || !g_meal) return -1;
        g_touch = [[MGTouch alloc] initWithFrame:win.contentView.bounds];
        g_touch.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        [g_touch registerForDraggedTypes:@[NSPasteboardTypeFileURL]];
        [win.contentView addSubview:g_touch];
        blood_mac_set_post_pass(host, draw, NULL);
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        EventTypeSpec kind = { kEventClassKeyboard, kEventHotKeyPressed };
        static EventHotKeyRef key;
        InstallApplicationEventHandler(hotkey, 1, &kind, NULL, NULL);
        RegisterEventHotKey(kVK_ANSI_M, controlKey | optionKey, (EventHotKeyID){ 'mcph', 1 }, GetApplicationEventTarget(), 0, &key);
        return 0;
    }
}

// Bit 0: the pointer is on the cell, the result or its buttons. Bit 1: the left button is down.
// Above that: which button the pointer is on, counting from 1.
int32_t mg_pose(const uint8_t *frame, size_t fn, const uint8_t *params, size_t pn, const float *food, size_t n) {
    if (fn > sizeof g_frame || pn > sizeof g_params || n < 25) return 0;
    pthread_mutex_lock(&g_mu);
    memcpy(g_frame, frame, g_frame_n = fn);
    memcpy(g_params, params, g_params_n = pn);
    memcpy(&g_food, food, sizeof g_food);
    pthread_mutex_unlock(&g_mu);
    @autoreleasepool {
        g_touch.cell = NSMakeRect(food[6] - food[8], food[7] - food[8], food[8] * 2, food[8] * 2);
        id<MTLTexture> pic = g_pics[2];
        CGFloat big = MAX(MAX(pic.width, pic.height), 1), half_w = food[2] * (pic ? pic.width / big : 1), half_h = food[2] * (pic ? pic.height / big : 1);
        g_touch.result = NSMakeRect(food[0] - half_w, food[1] - half_h, half_w * 2, half_h * 2);
        g_touch.card = NSMakeRect(food[16], food[17], food[18], food[19]);
        g_touch.buttons = NSMakeRect(food[10], food[11], food[12], food[13]);
        g_touch.strip = NSMakeRect(food[20], food[21], food[22], food[23]);
        // Empty parts of the window must not block what is under them. While a button is down the
        // window listens everywhere, so that a file can be dropped on a label.
        NSWindow *w = g_touch.window;
        NSPoint p = [g_touch at:[w convertPointFromScreen:NSEvent.mouseLocation]];
        int32_t row = 0;
        if (food[13] > 0 && NSPointInRect(p, g_touch.buttons)) {
            int32_t cols = (int32_t)food[14], x = (int32_t)((p.x - food[10]) / food[12] * cols), y = (int32_t)((p.y - food[11]) / food[13] * food[15]);
            row = 1 + y * cols + x;
        }
        BOOL on = row || (g_result && NSPointInRect(p, g_touch.card)) || hypot(p.x - food[6], p.y - food[7]) < food[8] * 1.1;
        BOOL down = (NSEvent.pressedMouseButtons & 1) != 0, hot = on || down;
        if (w && w.ignoresMouseEvents == hot) w.ignoresMouseEvents = !hot;
        if (w && fabs(w.alphaValue - food[9]) > 0.001) w.alphaValue = food[9];
        return (on ? 1 : 0) | (down ? 2 : 0) | row << 2 | [g_touch place:p] << 16;
    }
}

int32_t mg_picture(int32_t slot, const uint8_t *path, size_t n) {
    if (slot < 1 || slot > 2) return -1;
    @autoreleasepool {
        NSData *bytes = [NSData dataWithContentsOfFile:str(path, n)];
        CGImageSourceRef src = bytes ? CGImageSourceCreateWithData((__bridge CFDataRef)bytes, NULL) : NULL;
        NSDictionary *o = @{ (id)kCGImageSourceCreateThumbnailFromImageAlways: @YES, (id)kCGImageSourceThumbnailMaxPixelSize: slot == 2 ? @1024 : @256, (id)kCGImageSourceCreateThumbnailWithTransform: @YES };
        CGImageRef img = src ? CGImageSourceCreateThumbnailAtIndex(src, 0, (__bridge CFDictionaryRef)o) : NULL;
        if (src) CFRelease(src);
        if (!img) {
            NSRect r = NSMakeRect(0, 0, 256, 256);
            img = CGImageRetain([[NSWorkspace.sharedWorkspace iconForFile:str(path, n)] CGImageForProposedRect:&r context:nil hints:nil]);
        }
        if (!img) return fail(@"No preview for that file");
        size_t w = CGImageGetWidth(img), h = CGImageGetHeight(img);
        NSMutableData *px = [NSMutableData dataWithLength:w * h * 4];
        CGColorSpaceRef rgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CGContextRef c = CGBitmapContextCreate(px.mutableBytes, w, h, 8, w * 4, rgb, kCGImageAlphaPremultipliedLast);
        CGColorSpaceRelease(rgb);
        if (c) { CGContextDrawImage(c, CGRectMake(0, 0, w, h), img); CGContextRelease(c); }
        CGImageRelease(img);
        MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:w height:h mipmapped:NO];
        id<MTLTexture> t = [g_device newTextureWithDescriptor:d];
        [t replaceRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:0 withBytes:px.bytes bytesPerRow:w * 4];
        pthread_mutex_lock(&g_mu);
        g_pics[slot] = t;
        pthread_mutex_unlock(&g_mu);
        return t ? 0 : -1;
    }
}

// A picture that Blood has made or kept, with straight alpha. The rest the Mac reads by itself.
void mg_pixels(int32_t slot, uint32_t w, uint32_t h, const uint8_t *px, size_t n) {
    if (slot < 1 || slot > 2 || !w || !h || n < (size_t)w * h * 4) return;
    @autoreleasepool {
        NSMutableData *d = [NSMutableData dataWithBytes:px length:(size_t)w * h * 4];
        uint8_t *q = d.mutableBytes;
        for (size_t i = 0; i < (size_t)w * h; i++) { uint32_t a = q[i * 4 + 3]; for (int k = 0; k < 3; k++) q[i * 4 + k] = (uint8_t)((q[i * 4 + k] * a + 127) / 255); }
        id<MTLTexture> t = [g_device newTextureWithDescriptor:[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:w height:h mipmapped:NO]];
        [t replaceRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:0 withBytes:q bytesPerRow:w * 4];
        pthread_mutex_lock(&g_mu);
        if (t) g_pics[slot] = t;
        pthread_mutex_unlock(&g_mu);
    }
}
// Blood hides the one window there is.
void mg_stock(uint32_t w, uint32_t h, const uint8_t *px, size_t n, const uint8_t *png, size_t m) { (void)w; (void)h; (void)px; (void)n; (void)png; (void)m; }
void mg_hide(void) {}
void mg_front(uint64_t host) {
    @autoreleasepool {
        [NSApp activateIgnoringOtherApps:YES];
        [(__bridge NSWindow *)blood_mac_nswindow(host) makeKeyAndOrderFront:nil];
    }
}

void mg_row(const uint8_t *p, size_t n) { @autoreleasepool { g_row = n ? [str(p, n) componentsSeparatedByString:[NSString stringWithFormat:@"%C", (unichar)0]] : nil; } }
void mg_result(const uint8_t *p, size_t n) { @autoreleasepool { g_result = n ? str(p, n) : nil; } }

int64_t mg_poll(uint8_t *out, size_t cap) {
    @autoreleasepool {
        g_woken = false;
        if (!g_events.count) return 0;
        NSString *e = g_events[0];
        [g_events removeObjectAtIndex:0];
        return give(e, out, cap);
    }
}

int64_t mg_error(uint8_t *out, size_t cap) { @autoreleasepool { return give(g_error, out, cap); } }

uint64_t mg_frames(void) { return atomic_load(&g_frames); }

// ---- HEIC, the photos of an iPhone ----

typedef struct { uint8_t *px, *icc; size_t n, m; } Photo;

uint64_t mg_photo_open(const uint8_t *p, size_t n, uint64_t most, uint32_t *about, size_t an) {
    if (an < 4) return 0;
    about[0] = 0;
    @autoreleasepool {
        CFDataRef bytes = CFDataCreateWithBytesNoCopy(NULL, p, (CFIndex)n, kCFAllocatorNull);
        CGImageSourceRef src = CGImageSourceCreateWithData(bytes, NULL);
        size_t at = src ? CGImageSourceGetPrimaryImageIndex(src) : 0;
        NSDictionary *said = src ? CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(src, at, NULL)) : nil;
        uint64_t w = [said[(id)kCGImagePropertyPixelWidth] unsignedLongLongValue], h = [said[(id)kCGImagePropertyPixelHeight] unsignedLongLongValue];
        CGImageRef img = w && h && w <= 65535 && h <= 65535 && w * h <= most ? CGImageSourceCreateImageAtIndex(src, at, (__bridge CFDictionaryRef)@{ (id)kCGImageSourceShouldCache: @NO }) : NULL;
        Photo *o = NULL;
        if (img) {
            w = CGImageGetWidth(img); h = CGImageGetHeight(img);
            // The colours stay as they are, and their profile goes along.
            CGColorSpaceRef own = CGImageGetColorSpace(img), space = own && CGColorSpaceGetModel(own) == kCGColorSpaceModelRGB && CGColorSpaceSupportsOutput(own) ? CGColorSpaceRetain(own) : CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
            NSData *icc = CFBridgingRelease(CGColorSpaceCopyICCData(space));
            CGImageAlphaInfo a = CGImageGetAlphaInfo(img);
            BOOL clear = a != kCGImageAlphaNone && a != kCGImageAlphaNoneSkipFirst && a != kCGImageAlphaNoneSkipLast;
            o = calloc(1, sizeof *o);
            o->n = w * h * 4;
            o->px = calloc(1, o->n);
            CGContextRef c = o->px ? CGBitmapContextCreate(o->px, w, h, 8, w * 4, space, (CGBitmapInfo)(clear ? kCGImageAlphaPremultipliedLast : kCGImageAlphaNoneSkipLast)) : NULL;
            if (c) {
                CGContextDrawImage(c, CGRectMake(0, 0, w, h), img);
                CGContextRelease(c);
                for (size_t i = 0; i < o->n; i += 4) {
                    uint32_t s = clear ? o->px[i + 3] : 255;
                    o->px[i + 3] = (uint8_t)s;
                    if (s && s < 255) for (int k = 0; k < 3; k++) o->px[i + (size_t)k] = (uint8_t)MIN(255u, (o->px[i + (size_t)k] * 255u + s / 2) / s);
                }
                if (icc.length && icc.length < 4000000 && (o->icc = malloc(icc.length))) { memcpy(o->icc, icc.bytes, icc.length); o->m = icc.length; }
                uint32_t turn = [said[(id)kCGImagePropertyOrientation] unsignedIntValue];
                about[0] = (uint32_t)w; about[1] = (uint32_t)h; about[2] = turn ? turn : 1; about[3] = (uint32_t)o->m;
            } else { free(o->px); free(o); o = NULL; }
            CGColorSpaceRelease(space);
            CGImageRelease(img);
        }
        if (src) CFRelease(src);
        CFRelease(bytes);
        return (uint64_t)(uintptr_t)o;
    }
}

void mg_photo_take(uint64_t photo, uint8_t *px, size_t n, uint8_t *icc, size_t m) {
    Photo *o = (Photo *)(uintptr_t)photo;
    if (o->n) memcpy(px, o->px, MIN(n, o->n));
    if (o->m) memcpy(icc, o->icc, MIN(m, o->m));
    free(o->px); free(o->icc); free(o);
}
