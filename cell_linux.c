// The Linux part: the cell's own see-through window, files dragged in and out, the clipboard, the
// icon in the top bar, the shortcut key, the Trash, and what wakes the app. Everything else is Blood.
// It speaks X11, which Ubuntu's Wayland desktop runs too: there it is the only way for an app to
// stay on top of the others. The cell is drawn off screen by wgpu, which Blood needs anyway.
#define _GNU_SOURCE
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <systemd/sd-bus.h>
#include <time.h>
#include <unistd.h>
#include <webgpu/webgpu.h>
#include <webgpu/wgpu.h>
#include <xcb/randr.h>
#include <xcb/shape.h>
#include <xcb/xcb.h>
#include <xcb/xfixes.h>

extern void blood_linux_wake_ui(void);
extern char **environ;

#define BUS "io.github.matholamew.Macrophage"
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define MIN(a, b) ((a) < (b) ? (a) : (b))

typedef struct { float x, y, w, h; } Box;
typedef struct { uint8_t *p; size_t n; } Bytes;

// g_mu guards everything that both the app's thread and this file's own thread touch.
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static char g_why[256];
static _Atomic uint64_t g_frames;
static bool g_wayland;

// Blood opens its windows before it calls anything here, and picks Wayland when it can. The cell
// and the labels beside it have to be on the same system, so this runs before `main`.
__attribute__((constructor)) static void prefer_x11(void) {
    const char *x = getenv("DISPLAY"), *w = getenv("WAYLAND_DISPLAY"), *kind = getenv("XDG_SESSION_TYPE");
    g_wayland = (w && *w) || (kind && !strcmp(kind, "wayland"));
    if (x && *x) unsetenv("WAYLAND_DISPLAY");
}

static int32_t fail(const char *why) { snprintf(g_why, sizeof g_why, "%s", why); return -1; }
static int64_t give(const char *s, uint8_t *out, size_t cap) { size_t n = MIN(strlen(s), cap); memcpy(out, s, n); return (int64_t)n; }
static char *text(const uint8_t *p, size_t n) { return strndup(p ? (const char *)p : "", n); }
static uint64_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000; }
__attribute__((format(printf, 1, 2))) static char *fmt(const char *f, ...) { char *s = NULL; va_list a; va_start(a, f); if (vasprintf(&s, f, a) < 0) s = strdup(""); va_end(a); return s; }

// ---- Lines for Blood, and orders for this file's own thread ----

typedef struct Line { struct Line *next; char *s; } Line;
static Line *g_events, *g_orders;
static int g_poke = -1, g_notify = -1, g_watched = -1;
static void push(Line **to, char *s) { Line *l = calloc(1, sizeof *l); l->s = s; pthread_mutex_lock(&g_mu); while (*to) to = &(*to)->next; *to = l; pthread_mutex_unlock(&g_mu); }
static char *pull(Line **from) { pthread_mutex_lock(&g_mu); Line *l = *from; char *s = NULL; if (l) { *from = l->next; s = l->s; free(l); } pthread_mutex_unlock(&g_mu); return s; }
static void post(char *s) { push(&g_events, s); blood_linux_wake_ui(); }
static void order(char *s) { push(&g_orders, s); uint64_t one = 1; if (g_poke >= 0) (void)!write(g_poke, &one, 8); }

int64_t mg_poll(uint8_t *out, size_t cap) { char *s = pull(&g_events); if (!s) return 0; int64_t n = give(s, out, cap); free(s); return n; }
int64_t mg_error(uint8_t *out, size_t cap) { return give(g_why, out, cap); }
uint64_t mg_frames(void) { return atomic_load(&g_frames); }

// ---- X11 ----

static xcb_connection_t *g_x;
static xcb_screen_t *g_screen;
static xcb_window_t g_win, g_labels, g_ghost;
static xcb_visualid_t g_visual;
static xcb_colormap_t g_colors;
static xcb_gcontext_t g_gc;
static uint8_t g_fixes_event;
static int g_px, g_py, g_pw, g_ph;     // the window, in pixels
static float g_scale = 1;
static int32_t g_corner;
static bool g_replace = true, g_mapped, g_inside, g_over, g_moved;
static int g_raise;
static int g_waited;                   // frames spent waiting for Blood's window, to be shown after it
static Box g_cell_box, g_result_box, g_button_box, g_card_box;
static float g_mx, g_my;               // the pointer in the window, in points
static char *g_result;
enum { ROW = 8 };
static char *g_row[ROW];               // the finished pictures that hang side by side, and "" for "+5"
static int g_row_n;
static Box g_row_box;
static uint64_t g_drag_since;          // a picture is being dragged in another app
static _Atomic uint64_t g_hold_until;  // a hand is on the picture, or has just pulled it away
static _Atomic bool g_reshape;         // the window's shape was changed behind listen_where's back

enum { A_AWARE, A_ENTER, A_POSITION, A_STATUS, A_LEAVE, A_DROP, A_FINISHED, A_DND, A_TYPES, A_COPY, A_URIS, A_TARGETS, A_CLIPBOARD, A_PROP, A_PROP2, A_PNG, A_JPEG, A_WEBP, A_GNOME, A_WORK, A_PID, A_OPACITY, A_TYPE, A_NOTE, A_TIME, A_MANY };
static const char *const kAtoms[A_MANY] = { "XdndAware", "XdndEnter", "XdndPosition", "XdndStatus", "XdndLeave", "XdndDrop", "XdndFinished", "XdndSelection", "XdndTypeList", "XdndActionCopy", "text/uri-list", "TARGETS", "CLIPBOARD", "MACROPHAGE", "MACROPHAGE_PEEK", "image/png", "image/jpeg", "image/webp", "x-special/gnome-copied-files", "_NET_WORKAREA", "_NET_WM_PID", "_NET_WM_WINDOW_OPACITY", "_NET_WM_WINDOW_TYPE", "_NET_WM_WINDOW_TYPE_NOTIFICATION", "TIMESTAMP" };
static xcb_atom_t g_atom[A_MANY];

static xcb_get_property_reply_t *prop(xcb_window_t w, xcb_atom_t a, bool take) { return xcb_get_property_reply(g_x, xcb_get_property(g_x, take, w, a, XCB_ATOM_ANY, 0, 1 << 20), NULL); }

static xcb_window_t new_window(int w, int h, uint32_t events) {
    xcb_window_t id = xcb_generate_id(g_x);
    // Back pixel, border pixel, override redirect, events, colour map: in the order of their bits.
    uint32_t v[] = { 0, 0, 1, events, g_colors };
    xcb_create_window(g_x, 32, id, g_screen->root, 0, 0, (uint16_t)w, (uint16_t)h, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT, g_visual,
                      XCB_CW_BACK_PIXEL | XCB_CW_BORDER_PIXEL | XCB_CW_OVERRIDE_REDIRECT | XCB_CW_EVENT_MASK | XCB_CW_COLORMAP, v);
    xcb_change_property(g_x, XCB_PROP_MODE_REPLACE, id, g_atom[A_TYPE], XCB_ATOM_ATOM, 32, 1, &g_atom[A_NOTE]);
    xcb_change_property(g_x, XCB_PROP_MODE_REPLACE, id, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8, 15, "Macrophage cell");
    return id;
}

// Blood's own window with the labels. Blood tells nobody its number, so look for it.
static xcb_window_t find_labels(void) {
    xcb_window_t found = 0;
    xcb_query_tree_reply_t *t = xcb_query_tree_reply(g_x, xcb_query_tree(g_x, g_screen->root), NULL);
    if (!t) return 0;
    xcb_window_t *kids = xcb_query_tree_children(t);
    for (int i = 0; i < xcb_query_tree_children_length(t) && !found; i++) {
        xcb_get_property_reply_t *pid = prop(kids[i], g_atom[A_PID], false);
        bool ours = pid && pid->value_len == 1 && *(uint32_t *)xcb_get_property_value(pid) == (uint32_t)getpid();
        free(pid);
        if (!ours) continue;
        xcb_get_property_reply_t *name = prop(kids[i], XCB_ATOM_WM_NAME, false);
        if (name && xcb_get_property_value_length(name) == 10 && !memcmp(xcb_get_property_value(name), "Macrophage", 10)) found = kids[i];
        free(name);
    }
    free(t);
    return found;
}

// The window for marking a picture up is one of Blood's too, and a desktop would put a title bar on it.
// Blood cannot ask for none, so it is asked here, while Blood is still busy making the window. When
// that comes too late the bar goes away again.
static xcb_window_t find_titled(xcb_window_t in, const char *title, int deep) {
    xcb_window_t found = 0;
    xcb_query_tree_reply_t *t = xcb_query_tree_reply(g_x, xcb_query_tree(g_x, in), NULL);
    if (!t) return 0;
    xcb_window_t *kids = xcb_query_tree_children(t);
    int n = xcb_query_tree_children_length(t);
    for (int i = n - 1; i >= 0 && !found; i--) {
        xcb_get_property_reply_t *name = prop(kids[i], XCB_ATOM_WM_NAME, false);
        if (name && (size_t)xcb_get_property_value_length(name) == strlen(title) && !memcmp(xcb_get_property_value(name), title, strlen(title))) found = kids[i];
        free(name);
        if (!found && deep) found = find_titled(kids[i], title, deep - 1);
    }
    free(t);
    return found;
}

static void *no_title_bar(void *unused) {
    (void)unused;
    static const char kHints[] = "_MOTIF_WM_HINTS";
    xcb_intern_atom_reply_t *a = xcb_intern_atom_reply(g_x, xcb_intern_atom(g_x, 0, sizeof kHints - 1, kHints), NULL);
    for (int i = 0; a && i < 500; i++) {
        xcb_window_t w = find_titled(g_screen->root, "macrophage mark up", i % 50 == 49);
        if (w) {
            uint32_t bare[5] = { 2, 0, 0, 0, 0 };   // "decorations" is given, and there are none
            xcb_change_property(g_x, XCB_PROP_MODE_REPLACE, w, a->atom, a->atom, 32, 5, bare);
            xcb_flush(g_x);
            break;
        }
        usleep(2000);
    }
    free(a);
    // Waiting for answers may have put events in the queue with nothing to announce them.
    uint64_t one = 1;
    (void)!write(g_poke, &one, 8);
    return NULL;
}

// Blood's window takes the mouse on Linux, whatever it is told. X11 gives a drag to the window in
// front, but Ubuntu's own desktop gives it to this one, which knows nothing about files. It would
// also block what is under the empty parts.
static void deafen_labels(void) {
    if (g_labels) xcb_shape_rectangles(g_x, XCB_SHAPE_SO_SET, XCB_SHAPE_SK_INPUT, XCB_CLIP_ORDERING_UNSORTED, g_labels, 0, 0, 0, NULL);
}

static bool labels_shown(void) {
    xcb_get_window_attributes_reply_t *a = g_labels ? xcb_get_window_attributes_reply(g_x, xcb_get_window_attributes(g_x, g_labels), NULL) : NULL;
    bool yes = a && a->map_state == XCB_MAP_STATE_VIEWABLE;
    free(a);
    return yes;
}

// The part of the screen under the pointer that the desktop leaves free.
static void free_area(int *x, int *y, int *w, int *h) {
    xcb_query_pointer_reply_t *p = xcb_query_pointer_reply(g_x, xcb_query_pointer(g_x, g_screen->root), NULL);
    int px = p ? p->root_x : 0, py = p ? p->root_y : 0;
    free(p);
    *x = *y = 0; *w = g_screen->width_in_pixels; *h = g_screen->height_in_pixels;
    xcb_randr_get_monitors_reply_t *m = xcb_randr_get_monitors_reply(g_x, xcb_randr_get_monitors(g_x, g_screen->root, 1), NULL);
    if (m) for (xcb_randr_monitor_info_iterator_t i = xcb_randr_get_monitors_monitors_iterator(m); i.rem; xcb_randr_monitor_info_next(&i)) {
        xcb_randr_monitor_info_t *d = i.data;
        if (px >= d->x && px < d->x + d->width && py >= d->y && py < d->y + d->height) { *x = d->x; *y = d->y; *w = d->width; *h = d->height; }
    }
    free(m);
    xcb_get_property_reply_t *r = prop(g_screen->root, g_atom[A_WORK], false);
    if (r && r->value_len >= 4) {
        int32_t *a = xcb_get_property_value(r);
        int l = MAX(*x, a[0]), t = MAX(*y, a[1]), right = MIN(*x + *w, a[0] + a[2]), low = MIN(*y + *h, a[1] + a[3]);
        if (right - l >= g_pw && low - t >= g_ph) { *x = l; *y = t; *w = right - l; *h = low - t; }
    }
    free(r);
}

// Puts the cell in its corner. If it was moved by hand, and neither the corner nor the screen
// changed, it stays where it was put.
static void settle(void) {
    static int32_t had = -1;
    static int hx, hy;
    int x, y, w, h;
    free_area(&x, &y, &w, &h);
    if (g_corner == had && hx == x && hy == y) return;
    had = g_corner; hx = x; hy = y;
    g_px = g_corner & 1 ? x + w - g_pw : x;
    g_py = g_corner & 2 ? y : y + h - g_ph;
}
void mg_place(int32_t corner) { g_corner = corner; g_replace = true; }

// Where the cell's window is, and the free part of its screen, in points. Asked just before the window
// for marking up opens.
int64_t mg_room(uint8_t *out, size_t cap) {
    pthread_t bare;
    if (!pthread_create(&bare, NULL, no_title_bar, NULL)) pthread_detach(bare);
    int x, y, w, h;
    free_area(&x, &y, &w, &h);
    pthread_mutex_lock(&g_mu);
    float s = g_scale;
    char *t = fmt("%d %d %d %d %d %d %d %d", (int)(g_px / s), (int)(g_py / s), (int)(g_pw / s), (int)(g_ph / s), (int)(x / s), (int)(y / s), (int)(w / s), (int)(h / s));
    pthread_mutex_unlock(&g_mu);
    int64_t n = give(t, out, cap);
    free(t);
    return n;
}

static void move_to(int x, int y) {
    uint32_t v[] = { (uint32_t)x, (uint32_t)y };
    xcb_configure_window(g_x, g_win, XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y, v);
    if (g_labels) xcb_configure_window(g_x, g_labels, XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y, v);
}

static bool in(Box b, float x, float y) { return x >= b.x && y >= b.y && x < b.x + b.w && y < b.y + b.h; }
// Which place in the row this is, counting from 1.
static int place_at(float x, float y) { return g_row_n && in(g_row_box, x, y) ? 1 + MIN(g_row_n - 1, (int)((x - g_row_box.x) / g_row_box.w * (float)g_row_n)) : 0; }

// Empty parts of the window must not block what is under them. While a file is being dragged the
// window listens everywhere, so that it can be dropped on a label.
static void listen_where(bool everywhere, Box cell, Box card) {
    static xcb_rectangle_t had[14];
    static int had_n = -1;
    xcb_rectangle_t r[14] = { 0 };
    int n = 0;
    if (everywhere) r[n++] = (xcb_rectangle_t){ 0, 0, (uint16_t)g_pw, (uint16_t)g_ph };
    else {
        float rad = cell.w * 0.55f, cx = cell.x + cell.w / 2, cy = cell.y + cell.h / 2;
        for (int i = 0; i < 11; i++) {
            float a = -1 + i * 2 / 11.0f, half = rad * sqrtf(1 - fminf(a * a, (a + 2 / 11.0f) * (a + 2 / 11.0f)));
            r[n++] = (xcb_rectangle_t){ (int16_t)((cx - half) * g_scale), (int16_t)((cy + a * rad) * g_scale), (uint16_t)(half * 2 * g_scale), (uint16_t)(rad * 2 / 11 * g_scale + 1) };
        }
        if (card.w > 0 && card.h > 0) r[n++] = (xcb_rectangle_t){ (int16_t)(card.x * g_scale), (int16_t)(card.y * g_scale), (uint16_t)(card.w * g_scale), (uint16_t)(card.h * g_scale) };
    }
    if (n == had_n && !memcmp(r, had, sizeof r) && !atomic_exchange(&g_reshape, false)) return;
    memcpy(had, r, sizeof r);
    had_n = n;
    xcb_shape_rectangles(g_x, XCB_SHAPE_SO_SET, XCB_SHAPE_SK_INPUT, XCB_CLIP_ORDERING_UNSORTED, g_win, 0, 0, (uint32_t)n, r);
}

// ---- Drawing ----

static WGPUInstance g_gpu;
static WGPUDevice g_dev;
static WGPUQueue g_queue;
static WGPURenderPipeline g_cell, g_meal;
static WGPUBuffer g_frame_buf, g_param_buf, g_food_buf, g_back;
static WGPUBindGroup g_cell_bind, g_meal_bind[3];
static WGPUTexture g_target;
static WGPUTextureView g_target_view;
static WGPUSampler g_sampler;
static int g_tw, g_th;
static float g_ratio[3][2];
static Bytes g_thumb;                  // the finished picture, small, for under the pointer
static int g_thumb_w, g_thumb_h;

// The picture being eaten: it breaks up along a noise pattern with an enzyme-red edge.
static const char kMeal[] =
"struct F { view: vec4f, at: vec2f, half: f32, dissolve: f32, time: f32, a: f32, b: f32, c: f32 }\n"
"struct V { @builtin(position) at: vec4f, @location(0) q: vec2f }\n"
"@group(0) @binding(0) var<uniform> f: F; @group(0) @binding(1) var pic: texture_2d<f32>; @group(0) @binding(2) var s: sampler;\n"
"fn hs(q: vec2f) -> f32 { return fract(sin(dot(q, vec2f(127.1, 311.7))) * 43758.5453); }\n"
"fn ns(q: vec2f) -> f32 { let i = floor(q); var g = fract(q); g = g * g * (3.0 - 2.0 * g);\n"
"  return mix(mix(hs(i), hs(i + vec2f(1.0, 0.0)), g.x), mix(hs(i + vec2f(0.0, 1.0)), hs(i + vec2f(1.0, 1.0)), g.x), g.y); }\n"
"@vertex fn vs(@builtin(vertex_index) id: u32) -> V {\n"
"  let a = vec2f(f32(id & 1u), f32(id >> 1u)); let w = f.dissolve * 0.5 * sin(f.time * 5.0);\n"
"  var e = (a - 0.5) * 2.0 * f.half * f.view.zw; e = vec2f(e.x * cos(w) - e.y * sin(w), e.x * sin(w) + e.y * cos(w));\n"
"  let k = (f.at + e) / f.view.xy * 2.0 - 1.0; return V(vec4f(k.x, -k.y, 0.0, 1.0), a); }\n"
"@fragment fn fs(v: V) -> @location(0) vec4f { let q = v.q;\n"
"  var x = textureSample(pic, s, q + f.dissolve * 0.06 * vec2f(sin(q.y * 14.0 + f.time * 4.0), cos(q.x * 14.0 + f.time * 4.0)));\n"
"  let n = ns(q * 7.0) * 0.65 + ns(q * 19.0) * 0.35; let z = f.dissolve * 1.15 - 0.08;\n"
"  let g = select(0.0, 1.0 - smoothstep(z + 0.03, z + 0.16, n), f.dissolve > 0.001);\n"
"  x = vec4f(mix(x.rgb, vec3f(0.83, 0.12, 0.42) * x.a, g), x.a); return x * smoothstep(z, z + 0.05, n); }\n";

static WGPUStringView sv(const char *s, size_t n) { return (WGPUStringView){ s, n }; }
static void on_adapter(WGPURequestAdapterStatus st, WGPUAdapter a, WGPUStringView m, void *to, void *u) { (void)m; (void)u; if (st == WGPURequestAdapterStatus_Success) *(WGPUAdapter *)to = a; }
static void on_device(WGPURequestDeviceStatus st, WGPUDevice d, WGPUStringView m, void *to, void *u) { (void)m; (void)u; if (st == WGPURequestDeviceStatus_Success) *(WGPUDevice *)to = d; }
static void on_map(WGPUMapAsyncStatus st, WGPUStringView m, void *to, void *u) { (void)m; (void)u; *(int *)to = st == WGPUMapAsyncStatus_Success ? 1 : -1; }
static void on_fault(WGPUDevice const *d, WGPUErrorType t, WGPUStringView m, void *a, void *b) { (void)d; (void)t; (void)a; (void)b; snprintf(g_why, sizeof g_why, "%.*s", (int)MIN(m.length, 240u), m.data ? m.data : ""); fprintf(stderr, "macrophage: gpu: %s\n", g_why); }

static WGPURenderPipeline pipeline(const char *code, size_t n, const char *vs, const char *fs, WGPUPrimitiveTopology shape) {
    WGPUShaderSourceWGSL src = { .chain.sType = WGPUSType_ShaderSourceWGSL, .code = sv(code, n) };
    WGPUShaderModuleDescriptor md = { .nextInChain = &src.chain };
    WGPUShaderModule m = wgpuDeviceCreateShaderModule(g_dev, &md);
    WGPUBlendComponent over = { WGPUBlendOperation_Add, WGPUBlendFactor_One, WGPUBlendFactor_OneMinusSrcAlpha };
    WGPUBlendState blend = { over, over };
    WGPUColorTargetState t = { .format = WGPUTextureFormat_BGRA8Unorm, .blend = &blend, .writeMask = WGPUColorWriteMask_All };
    WGPUFragmentState f = { .module = m, .entryPoint = sv(fs, strlen(fs)), .targetCount = 1, .targets = &t };
    WGPURenderPipelineDescriptor d = { .vertex = { .module = m, .entryPoint = sv(vs, strlen(vs)) }, .primitive = { .topology = shape }, .multisample = { .count = 1, .mask = ~0u }, .fragment = &f };
    WGPURenderPipeline p = wgpuDeviceCreateRenderPipeline(g_dev, &d);
    wgpuShaderModuleRelease(m);
    return p;
}

static WGPUBuffer buffer(size_t n, WGPUBufferUsage use) { WGPUBufferDescriptor d = { .usage = use | WGPUBufferUsage_CopyDst, .size = n }; return wgpuDeviceCreateBuffer(g_dev, &d); }

static WGPUBindGroup bind(WGPURenderPipeline p, const WGPUBindGroupEntry *e, size_t n) {
    WGPUBindGroupLayout l = wgpuRenderPipelineGetBindGroupLayout(p, 0);
    WGPUBindGroupDescriptor d = { .layout = l, .entryCount = n, .entries = e };
    WGPUBindGroup g = wgpuDeviceCreateBindGroup(g_dev, &d);
    wgpuBindGroupLayoutRelease(l);
    return g;
}

static int32_t start_gpu(const char *code, size_t n) {
    WGPUAdapter a = NULL;
    g_gpu = wgpuCreateInstance(NULL);
    // The cell is small and mostly asleep: a laptop's second graphics card should stay off.
    WGPURequestAdapterOptions o = { .powerPreference = WGPUPowerPreference_LowPower };
    wgpuInstanceRequestAdapter(g_gpu, &o, (WGPURequestAdapterCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = on_adapter, .userdata1 = &a });
    for (int i = 0; i < 200 && !a; i++) { wgpuInstanceProcessEvents(g_gpu); if (!a) usleep(5000); }
    if (!a) return fail("no graphics driver to draw with (Vulkan)");
    WGPUDeviceDescriptor dd = { .uncapturedErrorCallbackInfo = { .callback = on_fault } };
    wgpuAdapterRequestDevice(a, &dd, (WGPURequestDeviceCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = on_device, .userdata1 = &g_dev });
    for (int i = 0; i < 200 && !g_dev; i++) { wgpuInstanceProcessEvents(g_gpu); if (!g_dev) usleep(5000); }
    if (!g_dev) return fail("the graphics driver refused");
    g_queue = wgpuDeviceGetQueue(g_dev);
    g_cell = pipeline(code, n, "shader_vs", "shader_fs_pm", WGPUPrimitiveTopology_TriangleList);
    g_meal = pipeline(kMeal, sizeof kMeal - 1, "vs", "fs", WGPUPrimitiveTopology_TriangleStrip);
    if (!g_cell || !g_meal || g_why[0]) return -1;
    g_frame_buf = buffer(64, WGPUBufferUsage_Uniform);
    g_param_buf = buffer(256, WGPUBufferUsage_Uniform);
    g_food_buf = buffer(48, WGPUBufferUsage_Uniform);
    WGPUBindGroupEntry e[2] = { { .binding = 0, .buffer = g_frame_buf, .size = 32 }, { .binding = 1, .buffer = g_param_buf, .size = 64 } };
    g_cell_bind = bind(g_cell, e, 2);
    WGPUSamplerDescriptor sd = { .minFilter = WGPUFilterMode_Linear, .magFilter = WGPUFilterMode_Linear, .lodMaxClamp = 32, .maxAnisotropy = 1 };
    g_sampler = wgpuDeviceCreateSampler(g_dev, &sd);
    return 0;
}

static void size_target(int w, int h) {
    if (g_target && w == g_tw && h == g_th) return;
    if (g_target) { wgpuTextureViewRelease(g_target_view); wgpuTextureRelease(g_target); wgpuBufferRelease(g_back); }
    WGPUTextureDescriptor d = { .usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc, .dimension = WGPUTextureDimension_2D, .size = { (uint32_t)w, (uint32_t)h, 1 }, .format = WGPUTextureFormat_BGRA8Unorm, .mipLevelCount = 1, .sampleCount = 1 };
    g_target = wgpuDeviceCreateTexture(g_dev, &d);
    g_target_view = wgpuTextureCreateView(g_target, NULL);
    g_back = buffer((size_t)((w * 4 + 255) & ~255) * (size_t)h, WGPUBufferUsage_MapRead);
    g_tw = w; g_th = h;
}

// A picture for the cell to hold: 1 the one going in, 2 the result. Straight alpha, not large.
void mg_pixels(int32_t slot, uint32_t w, uint32_t h, const uint8_t *px, size_t n) {
    if (slot < 1 || slot > 2 || !g_dev || !w || !h || n < (size_t)w * h * 4) return;
    uint8_t *q = malloc((size_t)w * h * 4);
    for (size_t i = 0; i < (size_t)w * h; i++) { uint32_t a = px[i * 4 + 3]; for (int k = 0; k < 3; k++) q[i * 4 + k] = (uint8_t)((px[i * 4 + k] * a + 127) / 255); q[i * 4 + 3] = (uint8_t)a; }
    WGPUTextureDescriptor d = { .usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst, .dimension = WGPUTextureDimension_2D, .size = { w, h, 1 }, .format = WGPUTextureFormat_RGBA8Unorm, .mipLevelCount = 1, .sampleCount = 1 };
    WGPUTexture t = wgpuDeviceCreateTexture(g_dev, &d);
    wgpuQueueWriteTexture(g_queue, &(WGPUTexelCopyTextureInfo){ .texture = t, .aspect = WGPUTextureAspect_All }, q, (size_t)w * h * 4, &(WGPUTexelCopyBufferLayout){ .bytesPerRow = w * 4, .rowsPerImage = h }, &d.size);
    WGPUTextureView v = wgpuTextureCreateView(t, NULL);
    WGPUBindGroupEntry e[3] = { { .binding = 0, .buffer = g_food_buf, .size = 48 }, { .binding = 1, .textureView = v }, { .binding = 2, .sampler = g_sampler } };
    if (g_meal_bind[slot]) wgpuBindGroupRelease(g_meal_bind[slot]);
    g_meal_bind[slot] = bind(g_meal, e, 3);
    wgpuTextureViewRelease(v);
    wgpuTextureRelease(t);
    float big = (float)MAX(w, h);
    g_ratio[slot][0] = (float)w / big; g_ratio[slot][1] = (float)h / big;
    pthread_mutex_lock(&g_mu);
    if (slot == 2) { free(g_thumb.p); g_thumb = (Bytes){ q, (size_t)w * h * 4 }; g_thumb_w = (int)w; g_thumb_h = (int)h; q = NULL; }
    pthread_mutex_unlock(&g_mu);
    free(q);
}
// Blood sends the pixels a moment later. Until then nothing old may show.
int32_t mg_picture(int32_t slot, const uint8_t *p, size_t n) { (void)p; (void)n; if (slot == 1 && g_meal_bind[1]) { wgpuBindGroupRelease(g_meal_bind[1]); g_meal_bind[1] = NULL; } return 0; }

static void draw(const uint8_t *frame, size_t fn, const uint8_t *params, size_t pn, const float *food) {
    size_target(g_pw, g_ph);
    int slot = (int)food[5];
    WGPUBindGroup meal = slot > 0 && slot < 3 ? g_meal_bind[slot] : NULL;
    wgpuQueueWriteBuffer(g_queue, g_frame_buf, 0, frame, fn);
    wgpuQueueWriteBuffer(g_queue, g_param_buf, 0, params, pn);
    if (meal) {
        float f[12] = { (float)g_pw / g_scale, (float)g_ph / g_scale, g_ratio[slot][0], g_ratio[slot][1], food[0], food[1], food[2], food[3], food[4] };
        wgpuQueueWriteBuffer(g_queue, g_food_buf, 0, f, sizeof f);
    }
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_dev, NULL);
    WGPURenderPassColorAttachment c = { .view = g_target_view, .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED, .loadOp = WGPULoadOp_Clear, .storeOp = WGPUStoreOp_Store };
    WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(enc, &(WGPURenderPassDescriptor){ .colorAttachmentCount = 1, .colorAttachments = &c });
    if (meal) { wgpuRenderPassEncoderSetPipeline(pass, g_meal); wgpuRenderPassEncoderSetBindGroup(pass, 0, meal, 0, NULL); wgpuRenderPassEncoderDraw(pass, 4, 1, 0, 0); }
    wgpuRenderPassEncoderSetPipeline(pass, g_cell);
    wgpuRenderPassEncoderSetBindGroup(pass, 0, g_cell_bind, 0, NULL);
    wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
    wgpuRenderPassEncoderEnd(pass);
    wgpuRenderPassEncoderRelease(pass);
    uint32_t row = (uint32_t)((g_pw * 4 + 255) & ~255);
    size_t all = (size_t)row * (size_t)g_ph;
    wgpuCommandEncoderCopyTextureToBuffer(enc, &(WGPUTexelCopyTextureInfo){ .texture = g_target, .aspect = WGPUTextureAspect_All }, &(WGPUTexelCopyBufferInfo){ .buffer = g_back, .layout = { .bytesPerRow = row, .rowsPerImage = (uint32_t)g_ph } }, &(WGPUExtent3D){ (uint32_t)g_pw, (uint32_t)g_ph, 1 });
    WGPUCommandBuffer cb = wgpuCommandEncoderFinish(enc, NULL);
    wgpuQueueSubmit(g_queue, 1, &cb);
    wgpuCommandBufferRelease(cb);
    wgpuCommandEncoderRelease(enc);
    int got = 0;
    wgpuBufferMapAsync(g_back, WGPUMapMode_Read, 0, all, (WGPUBufferMapCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = on_map, .userdata1 = &got });
    for (int i = 0; i < 100 && !got; i++) wgpuDevicePoll(g_dev, true, NULL);
    const uint8_t *from = got == 1 ? wgpuBufferGetConstMappedRange(g_back, 0, all) : NULL;
    if (from) {
        uint32_t fade = (uint32_t)(fmaxf(0, fminf(1, food[9])) * 256);
        size_t line = (size_t)g_pw * 4;
        uint8_t *out = malloc(line * (size_t)g_ph);
        for (int y = 0; y < g_ph; y++) {
            memcpy(out + line * (size_t)y, from + (size_t)row * (size_t)y, line);
            if (fade < 256) for (size_t i = 0; i < line; i++) out[line * (size_t)y + i] = (uint8_t)(out[line * (size_t)y + i] * fade >> 8);
        }
        xcb_put_image(g_x, XCB_IMAGE_FORMAT_Z_PIXMAP, g_win, g_gc, (uint16_t)g_pw, (uint16_t)g_ph, 0, 0, 0, 32, (uint32_t)(line * (size_t)g_ph), out);
        free(out);
        wgpuBufferUnmap(g_back);
    }
    atomic_fetch_add(&g_frames, 1);
}

// Bit 0: the pointer is on the cell, the result or its buttons. Bit 1: something is being dragged.
// Above that: which button the pointer is on, counting from 1.
int32_t mg_pose(const uint8_t *frame, size_t fn, const uint8_t *params, size_t pn, const float *food, size_t n) {
    if (fn < 16 || fn > 64 || pn > 256 || n < 25 || !g_win) return 0;
    const float *f = (const float *)frame;
    int w = (int)f[0], h = (int)f[1];
    if (w != g_pw || h != g_ph) {
        g_pw = w; g_ph = h;
        uint32_t v[] = { (uint32_t)w, (uint32_t)h };
        xcb_configure_window(g_x, g_win, XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT, v);
        g_replace = true;
    }
    float s = f[3] > 0 ? f[3] : 1;
    float big = food[2];
    Box cell = { food[6] - food[8], food[7] - food[8], food[8] * 2, food[8] * 2 }, card = { food[16], food[17], food[18], food[19] };
    pthread_mutex_lock(&g_mu);
    g_scale = s;
    if (g_replace) settle();
    g_cell_box = cell;
    g_result_box = (Box){ food[0] - big * g_ratio[2][0], food[1] - big * g_ratio[2][1], big * g_ratio[2][0] * 2, big * g_ratio[2][1] * 2 };
    g_button_box = (Box){ food[10], food[11], food[12], food[13] };
    if (!g_result) card = (Box){ 0 };
    g_card_box = card;
    g_row_box = (Box){ food[20], food[21], food[22], food[23] };
    int32_t row = 0, nth = g_inside ? place_at(g_mx, g_my) : 0;
    if (g_inside && food[13] > 0 && in(g_button_box, g_mx, g_my)) row = 1 + (int32_t)((g_my - food[11]) / food[13] * food[15]) * (int32_t)food[14] + (int32_t)((g_mx - food[10]) / food[12] * food[14]);
    bool on = g_inside, down = g_over || g_moved, place = g_replace;
    uint64_t since = g_drag_since;
    int x = g_px, y = g_py;
    g_replace = false;
    pthread_mutex_unlock(&g_mu);
    if (since && !down) {
        // On Wayland an X11 program only sees the mouse button while the pointer is on its own windows.
        // Nor does it hear of the end of a drag, so ask now and then what is on offer: there is no
        // answer once it is over.
        if (g_wayland) {
            static uint64_t asked;
            uint64_t now = now_ms();
            if (now - asked > 500) { asked = now; xcb_convert_selection(g_x, g_win, g_atom[A_DND], g_atom[A_TARGETS], g_atom[A_TARGETS], XCB_CURRENT_TIME); }
            down = now - since < 5000;
        }
        else {
            xcb_query_pointer_reply_t *p = xcb_query_pointer_reply(g_x, xcb_query_pointer(g_x, g_screen->root), NULL);
            down = p && p->mask & XCB_BUTTON_MASK_1;
            free(p);
        }
        if (!down) { pthread_mutex_lock(&g_mu); g_drag_since = 0; pthread_mutex_unlock(&g_mu); }
    }
    if (!g_labels) { g_labels = find_labels(); place = true; deafen_labels(); }
    if (place || !g_mapped) move_to(x, y);
    // Ubuntu's own desktop only takes over a drag that starts while the pointer is still on the
    // window, and a quick hand is off the small picture before that.
    listen_where(down || (g_wayland && now_ms() < atomic_load(&g_hold_until)), cell, card);
    draw(frame, fn, params, pn, food);
    if (g_labels) {
        static uint32_t had = 1;
        uint32_t o = (uint32_t)(fmaxf(0, fminf(1, food[9])) * 4294967295.0);
        if (o != had) xcb_change_property(g_x, XCB_PROP_MODE_REPLACE, g_labels, g_atom[A_OPACITY], XCB_ATOM_CARDINAL, 32, 1, &o);
        had = o;
    }
    // Blood shows its window about now too, and the cell belongs in front of it: the black card is in
    // that one, the picture in ours. Raising is not enough on Ubuntu's own desktop (GNOME Shell 50),
    // which draws windows of this kind in the order they were shown. So ours goes second.
    bool ready = labels_shown();
    if (g_mapped && !ready && g_raise > 0 && g_waited < 60) { xcb_unmap_window(g_x, g_win); g_mapped = false; }
    if (!g_mapped && (ready || ++g_waited >= 60)) { xcb_map_window(g_x, g_win); g_mapped = true; g_raise = 12; }
    if (g_raise > 0) { g_raise--; uint32_t v = XCB_STACK_MODE_ABOVE; xcb_configure_window(g_x, g_win, XCB_CONFIG_WINDOW_STACK_MODE, &v); deafen_labels(); }
    xcb_flush(g_x);
    // Waiting for the answers above may have put events in the queue with nothing to announce them.
    uint64_t one = 1;
    (void)!write(g_poke, &one, 8);
    if (getenv("MG_HOVER")) { on = true; row = atoi(getenv("MG_HOVER")); }
    if (getenv("MG_BUTTON")) down = true;
    if (getenv("MG_PLACE")) { on = true; nth = atoi(getenv("MG_PLACE")); }
    return (on ? 1 : 0) | (down ? 2 : 0) | row << 2 | nth << 16;
}

void mg_front(uint64_t host) { (void)host; }
void mg_hide(void) {
    g_waited = 0;
    if (!g_mapped) return;
    xcb_unmap_window(g_x, g_win);
    xcb_flush(g_x);
    g_mapped = false;
    pthread_mutex_lock(&g_mu);
    g_inside = g_over = false;
    pthread_mutex_unlock(&g_mu);
}

void mg_row(const uint8_t *p, size_t n) {
    pthread_mutex_lock(&g_mu);
    while (g_row_n) free(g_row[--g_row_n]);
    for (size_t at = 0; n && at <= n && g_row_n < ROW;) {
        size_t end = at;
        while (end < n && p[end]) end++;
        g_row[g_row_n++] = text(p + at, end - at);
        at = end + 1;
    }
    pthread_mutex_unlock(&g_mu);
}
void mg_result(const uint8_t *p, size_t n) { pthread_mutex_lock(&g_mu); free(g_result); g_result = n ? text(p, n) : NULL; pthread_mutex_unlock(&g_mu); }

// ---- Files as other programs pass them on ----

static char *to_uri(const char *path) {
    char *out = malloc(strlen(path) * 3 + 8), *o = out + sprintf(out, "file://");
    for (const uint8_t *p = (const uint8_t *)path; *p; p++) {
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || strchr("/-_.~", *p)) *o++ = (char)*p;
        else o += sprintf(o, "%%%02X", *p);
    }
    *o = 0;
    return out;
}

// The path in one line of a list of files, or NULL when it is not a file on this computer.
static char *from_uri(const char *u, size_t n) {
    if (n < 7 || strncmp(u, "file://", 7)) return NULL;
    const char *slash = memchr(u + 7, '/', n - 7), *end = u + n;
    if (!slash) return NULL;
    char *out = malloc(n + 1), *o = out;
    for (const char *p = slash; p < end; p++) {
        unsigned c;
        if (*p == '%' && p + 2 < end && sscanf(p + 1, "%2x", &c) == 1) { *o++ = (char)c; p += 2; } else *o++ = *p;
    }
    *o = 0;
    // A line break in a name would look like another event to Blood.
    if (strchr(out, '\n') || strlen(out) != (size_t)(o - out)) { free(out); return NULL; }
    return out;
}

static bool is_picture(const char *path) {
    const char *dot = strrchr(path, '.');
    static const char *const known[] = { "png", "jpg", "jpeg", "webp", "gif", "bmp", "tif", "tiff", "tga", "qoi", "heic", "heif" };
    for (size_t i = 0; dot && i < sizeof known / sizeof *known; i++) if (!strcasecmp(dot + 1, known[i])) return true;
    return false;
}

// Calls `each` for every file in a list of them. Gives back how many there were.
static int each_file(xcb_get_property_reply_t *r, void (*each)(const char *, void *), void *ctx) {
    const char *p = r ? xcb_get_property_value(r) : NULL, *end = r ? p + xcb_get_property_value_length(r) : NULL;
    int n = 0;
    while (p && p < end) {
        const char *e = p;
        while (e < end && *e != '\r' && *e != '\n') e++;
        char *path = from_uri(p, (size_t)(e - p));
        if (path) { each(path, ctx); n++; free(path); }
        p = e + 1;
    }
    return n;
}

// ---- The clipboard ----

// The finished picture as a PNG too: hardly any app can paste a WebP.
static Bytes g_stock, g_clip_png, g_clip_file;
static char *g_clip_path;                 // one file, or several with line breaks between them
int32_t mg_ours(void) {
    xcb_get_selection_owner_reply_t *r = xcb_get_selection_owner_reply(g_x, xcb_get_selection_owner(g_x, g_atom[A_CLIPBOARD]), NULL);
    bool ours = r && r->owner == g_win;
    free(r);
    return ours;
}
void mg_stock(uint32_t w, uint32_t h, const uint8_t *px, size_t n, const uint8_t *png, size_t m) {
    (void)w; (void)h; (void)px; (void)n;
    pthread_mutex_lock(&g_mu);
    free(g_stock.p);
    g_stock = (Bytes){ malloc(m + 1), m };
    memcpy(g_stock.p, png, m);
    pthread_mutex_unlock(&g_mu);
}

// What is on the clipboard goes, if it came from here. Until the next one is ready there is no PNG to hand out.
void mg_uncopy(void) {
    pthread_mutex_lock(&g_mu);
    free(g_clip_file.p); free(g_clip_path); free(g_clip_png.p); free(g_stock.p);
    g_clip_file = g_clip_png = g_stock = (Bytes){ 0 };
    g_clip_path = NULL;
    pthread_mutex_unlock(&g_mu);
    order(strdup("uncopy"));
}

static Bytes read_file(const char *path) {
    Bytes b = { 0 };
    FILE *f = fopen(path, "rb");
    struct stat st;
    if (!f) return b;
    if (!fstat(fileno(f), &st) && S_ISREG(st.st_mode) && st.st_size > 0) { b.p = malloc((size_t)st.st_size); b.n = fread(b.p, 1, (size_t)st.st_size, f); }
    fclose(f);
    return b;
}

int32_t mg_copy(const uint8_t *p, size_t n) {
    // Several at once go as files alone: that is what mail and messages paste them from.
    bool several = memchr(p, 0, n) != NULL;
    char *path = malloc(n + 1);
    memcpy(path, p, n);
    path[n] = 0;
    for (size_t i = 0; i < n; i++) if (!path[i]) path[i] = '\n';
    Bytes file = several ? (Bytes){ 0 } : read_file(path);
    if (!several && !file.n) { free(file.p); free(path); return -1; }
    pthread_mutex_lock(&g_mu);
    free(g_clip_file.p); free(g_clip_path); free(g_clip_png.p);
    g_clip_file = file;
    g_clip_path = path;
    g_clip_png = (Bytes){ malloc(g_stock.n + 1), several ? 0 : g_stock.n };
    if (g_clip_png.n) memcpy(g_clip_png.p, g_stock.p, g_stock.n);
    pthread_mutex_unlock(&g_mu);
    order(strdup("copy"));
    return 0;
}

// Another program asks for what is on the clipboard, or for the file being dragged out.
static void answer(xcb_selection_request_event_t *r, const char *dragged) {
    xcb_atom_t prop_at = r->property ? r->property : r->target;
    bool drag = r->selection == g_atom[A_DND], done = true;
    pthread_mutex_lock(&g_mu);
    const char *path = drag ? dragged : g_clip_path, *dot = path && !strchr(path, '\n') ? strrchr(path, '.') : NULL;
    xcb_atom_t own = !dot ? 0 : !strcasecmp(dot, ".jpg") ? g_atom[A_JPEG] : !strcasecmp(dot, ".webp") ? g_atom[A_WEBP] : 0;
    size_t most = (size_t)xcb_get_maximum_request_length(g_x) * 4 - 64;
#define PUT(type, bits, n, p) xcb_change_property(g_x, XCB_PROP_MODE_REPLACE, r->requestor, prop_at, type, bits, (uint32_t)(n), p)
    if (!path) done = false;
    else if (r->target == g_atom[A_TARGETS]) {
        xcb_atom_t list[6] = { g_atom[A_TARGETS], g_atom[A_URIS] };
        int n = 2;
        if (!drag) { list[n++] = g_atom[A_GNOME]; if (g_clip_png.n) list[n++] = g_atom[A_PNG]; if (own) list[n++] = own; }
        PUT(XCB_ATOM_ATOM, 32, n, list);
    } else if (r->target == g_atom[A_URIS] || (!drag && r->target == g_atom[A_GNOME])) {
        bool uris = r->target == g_atom[A_URIS];
        char *names = strdup(path), *all = strdup(uris ? "" : "copy"), *rest = names;
        for (char *one; (one = strsep(&rest, "\n"));) {
            char *u = to_uri(one), *more = uris ? fmt("%s%s\r\n", all, u) : fmt("%s\n%s", all, u);
            free(u); free(all);
            all = more;
        }
        PUT(r->target, 8, strlen(all), all);
        free(names); free(all);
    } else if (!drag && r->target == g_atom[A_PNG] && g_clip_png.n && g_clip_png.n < most) PUT(r->target, 8, g_clip_png.n, g_clip_png.p);
    else if (!drag && own && r->target == own && g_clip_file.n < most) PUT(r->target, 8, g_clip_file.n, g_clip_file.p);
    else done = false;
#undef PUT
    pthread_mutex_unlock(&g_mu);
    xcb_selection_notify_event_t e = { .response_type = XCB_SELECTION_NOTIFY, .time = r->time, .requestor = r->requestor, .selection = r->selection, .target = r->target, .property = done ? prop_at : 0 };
    xcb_send_event(g_x, false, r->requestor, 0, (const char *)&e);
}

// ---- Dragging ----

static void tell(xcb_window_t to, int what, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    xcb_client_message_event_t m = { .response_type = XCB_CLIENT_MESSAGE, .format = 32, .window = to, .type = g_atom[what] };
    m.data.data32[0] = g_win; m.data.data32[1] = a; m.data.data32[2] = b; m.data.data32[3] = c; m.data.data32[4] = d;
    xcb_send_event(g_x, false, to, 0, (const char *)&m);
}

// Files coming in.
static xcb_window_t g_source;
static bool g_source_files, g_landing;   // what is being dragged on to the cell; and it was let go
static int g_drop_x, g_drop_y;
static uint32_t g_drop_time;
static void to_points(int rx, int ry, int *x, int *y) { pthread_mutex_lock(&g_mu); *x = MAX(0, (int)((float)(rx - g_px) / g_scale)); *y = MAX(0, (int)((float)(ry - g_py) / g_scale)); pthread_mutex_unlock(&g_mu); }
static void dropped(const char *path, void *ctx) { (void)ctx; post(fmt("drop %d %d %s", g_drop_x, g_drop_y, path)); }
static void any_picture(const char *path, void *ctx) { if (is_picture(path)) *(bool *)ctx = true; }
static void set_over(bool on) { pthread_mutex_lock(&g_mu); g_over = on; if (!on) g_drag_since = 0; pthread_mutex_unlock(&g_mu); }

static bool offers_files(xcb_client_message_event_t *m) {
    if (!(m->data.data32[1] & 1)) { for (int i = 2; i < 5; i++) if (m->data.data32[i] == g_atom[A_URIS]) return true; return false; }
    xcb_get_property_reply_t *r = prop(m->data.data32[0], g_atom[A_TYPES], false);
    bool yes = false;
    for (uint32_t i = 0; r && r->format == 32 && i < r->value_len; i++) if (((xcb_atom_t *)xcb_get_property_value(r))[i] == g_atom[A_URIS]) yes = true;
    free(r);
    return yes;
}

// The finished picture going out.
static struct { bool armed, tap, pic, going, sure, dropped, hidden; int x, y; xcb_window_t to; uint32_t version; char *held, *path; uint64_t since; } g_out;

// Under Wayland the desktop lays an unseen window over each program that is not an X11 one, to take
// files for it. When a drag comes to the same program as the one before, Ubuntu's desktop (mutter 50)
// forgets to show it again, but it still answers. So the last one is kept, for when there is no other.
static xcb_window_t g_bridge;
static bool unseen(xcb_window_t w) {
    xcb_get_window_attributes_reply_t *a = xcb_get_window_attributes_reply(g_x, xcb_get_window_attributes(g_x, w), NULL);
    bool yes = a && a->_class == XCB_WINDOW_CLASS_INPUT_ONLY;
    free(a);
    return yes;
}

// After a restart no window is known yet, though the desktop may have forgotten already. It keeps two,
// unmapped while unused, straight under the root, and answers through either.
static xcb_window_t find_bridge(void) {
    xcb_window_t found = 0;
    xcb_query_tree_reply_t *t = xcb_query_tree_reply(g_x, xcb_query_tree(g_x, g_screen->root), NULL);
    xcb_window_t *all = t ? xcb_query_tree_children(t) : NULL;
    for (int i = 0; t && !found && i < xcb_query_tree_children_length(t); i++) {
        if (!unseen(all[i])) continue;
        xcb_get_property_reply_t *r = prop(all[i], g_atom[A_AWARE], false);
        if (r && r->format == 32 && r->value_len && *(uint32_t *)xcb_get_property_value(r) >= 3) found = all[i];
        free(r);
    }
    free(t);
    return found;
}

// The window under the pointer that takes files, and the version of the rules it follows.
static xcb_window_t taker(int x, int y, uint32_t *version, bool *hidden) {
    xcb_window_t w = g_screen->root;
    bool program = false;
    *hidden = false;
    for (int depth = 0; depth < 32; depth++) {
        xcb_translate_coordinates_reply_t *t = xcb_translate_coordinates_reply(g_x, xcb_translate_coordinates(g_x, g_screen->root, w, (int16_t)x, (int16_t)y), NULL);
        xcb_window_t child = t ? t->child : 0;
        free(t);
        if (!child) break;
        w = child;
        xcb_get_property_reply_t *r = prop(w, g_atom[A_AWARE], false);
        uint32_t v = r && r->value_len ? *(uint32_t *)xcb_get_property_value(r) : 0;
        free(r);
        bool empty = g_wayland && unseen(w);
        if (v >= 3) { *version = MIN(v, 5); if (empty) g_bridge = w; return w; }
        if (!empty) program = true;
    }
    if (!g_wayland || program) return 0;
    if (!g_bridge && !(g_bridge = find_bridge())) return 0;
    *hidden = true;
    *version = 5;
    return g_bridge;
}

static void show_ghost(void) {
    pthread_mutex_lock(&g_mu);
    if (g_thumb.p) {
        int big = MAX(g_thumb_w, g_thumb_h), w = MAX(1, (int)(90 * g_scale) * g_thumb_w / big), h = MAX(1, (int)(90 * g_scale) * g_thumb_h / big);
        uint8_t *px = malloc((size_t)(w * h * 4));
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            // The average of what falls into this pixel.
            int x0 = x * g_thumb_w / w, x1 = MAX(x0 + 1, (x + 1) * g_thumb_w / w), y0 = y * g_thumb_h / h, y1 = MAX(y0 + 1, (y + 1) * g_thumb_h / h);
            uint32_t s[4] = { 0 }, n = 0;
            for (int v = y0; v < y1; v++) for (int u = x0; u < x1; u++, n++) for (int k = 0; k < 4; k++) s[k] += g_thumb.p[(v * g_thumb_w + u) * 4 + k];
            uint8_t *o = px + (y * w + x) * 4;
            o[0] = (uint8_t)(s[2] / n * 7 / 8); o[1] = (uint8_t)(s[1] / n * 7 / 8); o[2] = (uint8_t)(s[0] / n * 7 / 8); o[3] = (uint8_t)(s[3] / n * 7 / 8);
        }
        g_ghost = new_window(w, h, 0);
        // Nothing may land on it: the pointer has to see what is below.
        xcb_shape_rectangles(g_x, XCB_SHAPE_SO_SET, XCB_SHAPE_SK_INPUT, XCB_CLIP_ORDERING_UNSORTED, g_ghost, 0, 0, 0, NULL);
        xcb_pixmap_t pm = xcb_generate_id(g_x);
        xcb_create_pixmap(g_x, 32, pm, g_ghost, (uint16_t)w, (uint16_t)h);
        xcb_put_image(g_x, XCB_IMAGE_FORMAT_Z_PIXMAP, pm, g_gc, (uint16_t)w, (uint16_t)h, 0, 0, 0, 32, (uint32_t)(w * h * 4), px);
        xcb_change_window_attributes(g_x, g_ghost, XCB_CW_BACK_PIXMAP, &pm);
        xcb_free_pixmap(g_x, pm);
        free(px);
    }
    pthread_mutex_unlock(&g_mu);
}

static void end_out(const char *how) {
    if (g_ghost) { xcb_destroy_window(g_x, g_ghost); g_ghost = 0; }
    xcb_ungrab_pointer(g_x, XCB_CURRENT_TIME);
    g_out.going = g_out.dropped = g_out.armed = false;
    g_out.to = 0;
    post(!strcmp(how, "taken") && g_out.path ? fmt("taken %s", g_out.path) : strdup(how));
}

static void start_out(uint32_t t) {
    pthread_mutex_lock(&g_mu);
    free(g_out.path);
    g_out.path = g_out.held ? strdup(g_out.held) : NULL;
    pthread_mutex_unlock(&g_mu);
    g_out.armed = false;
    if (!g_out.path || access(g_out.path, R_OK)) { post(strdup("gone")); return; }
    g_out.going = true;
    atomic_store(&g_hold_until, now_ms() + 300);
    g_out.sure = g_out.hidden = false;
    g_out.to = 0;
    xcb_set_selection_owner(g_x, g_win, g_atom[A_DND], t);
    free(xcb_grab_pointer_reply(g_x, xcb_grab_pointer(g_x, false, g_win, XCB_EVENT_MASK_BUTTON_RELEASE | XCB_EVENT_MASK_BUTTON_MOTION, XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC, 0, 0, t), NULL));
    show_ghost();
}

static void carry_out(int x, int y, uint32_t t) {
    if (g_ghost) {
        uint32_t v[] = { (uint32_t)(x + 10), (uint32_t)(y + 10), XCB_STACK_MODE_ABOVE };
        xcb_configure_window(g_x, g_ghost, XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y | XCB_CONFIG_WINDOW_STACK_MODE, v);
        xcb_map_window(g_x, g_ghost);
    }
    uint32_t version = 5;
    bool hidden;
    xcb_window_t to = taker(x, y, &version, &hidden);
    if (to == g_win) to = 0;
    if (to != g_out.to || hidden != g_out.hidden) {
        if (g_out.to) tell(g_out.to, A_LEAVE, 0, 0, 0, 0);
        g_out.to = to;
        g_out.hidden = hidden;
        g_out.version = version;
        g_out.sure = false;
        if (to) tell(to, A_ENTER, version << 24, g_atom[A_URIS], 0, 0);
    }
    if (to) tell(to, A_POSITION, 0, (uint32_t)x << 16 | (uint32_t)(y & 0xffff), t, g_atom[A_COPY]);
}

// ---- The icon in the top bar, and the other things the desktop does for programs ----

static sd_bus *g_bus;
static char *g_menu;
static uint32_t g_menu_turn = 1;

// Line `i` of the menu, counting from 1: "id, tab, 1 if ticked, tab, words", or a dash.
typedef struct { bool there, rule, on; char id[32], words[256]; } Item;
static Item item(int i) {
    Item it = { 0 };
    pthread_mutex_lock(&g_mu);
    const char *p = g_menu;
    while (p && --i > 0) { p = strchr(p, '\n'); if (p) p++; }
    if (p && *p) {
        const char *end = strchrnul(p, '\n'), *a = memchr(p, '\t', (size_t)(end - p)), *b = a ? memchr(a + 1, '\t', (size_t)(end - a - 1)) : NULL;
        it.there = true;
        it.rule = !b;
        if (b) {
            snprintf(it.id, sizeof it.id, "%.*s", (int)(a - p), p);
            it.on = a[1] == '1';
            // An underscore would mark a letter to press.
            size_t n = 0;
            for (const char *q = b + 1; q < end && n + 2 < sizeof it.words; q++) { if (*q == '_') it.words[n++] = '_'; it.words[n++] = *q; }
        }
    }
    pthread_mutex_unlock(&g_mu);
    return it;
}

static int put_props(sd_bus_message *m, int id) {
    int r = sd_bus_message_open_container(m, 'a', "{sv}");
    if (id == 0) r = sd_bus_message_append(m, "{sv}", "children-display", "s", "submenu");
    else {
        Item it = item(id);
        if (it.rule) r = sd_bus_message_append(m, "{sv}", "type", "s", "separator");
        else {
            r = sd_bus_message_append(m, "{sv}{sv}", "label", "s", it.words, "enabled", "b", it.id[0] != 0);
            if (it.on) r = sd_bus_message_append(m, "{sv}{sv}", "toggle-type", "s", "checkmark", "toggle-state", "i", 1);
            if (!strcmp(it.id, "options")) {
                r = sd_bus_message_open_container(m, 'e', "sv");
                r = sd_bus_message_append(m, "s", "shortcut");
                r = sd_bus_message_append(m, "v", "aas", 1, 3, "Control", "Alt", "m");
                r = sd_bus_message_close_container(m);
            }
        }
    }
    r = sd_bus_message_close_container(m);
    return r;
}

static int menu_layout(sd_bus_message *q, void *u, sd_bus_error *e) {
    (void)u; (void)e;
    int32_t parent = 0, depth = 0;
    sd_bus_message_read(q, "ii", &parent, &depth);
    sd_bus_message *m = NULL;
    int r = sd_bus_message_new_method_return(q, &m);
    if (r < 0) return r;
    sd_bus_message_append(m, "u", g_menu_turn);
    sd_bus_message_open_container(m, 'r', "ia{sv}av");
    sd_bus_message_append(m, "i", parent);
    put_props(m, parent);
    sd_bus_message_open_container(m, 'a', "v");
    for (int i = 1; parent == 0 && depth != 0 && item(i).there; i++) {
        sd_bus_message_open_container(m, 'v', "(ia{sv}av)");
        sd_bus_message_open_container(m, 'r', "ia{sv}av");
        sd_bus_message_append(m, "i", i);
        put_props(m, i);
        sd_bus_message_append(m, "av", 0);
        sd_bus_message_close_container(m);
        sd_bus_message_close_container(m);
    }
    sd_bus_message_close_container(m);
    sd_bus_message_close_container(m);
    r = sd_bus_send(NULL, m, NULL);
    sd_bus_message_unref(m);
    return r < 0 ? r : 1;
}

static int menu_group(sd_bus_message *q, void *u, sd_bus_error *e) {
    (void)u; (void)e;
    const void *ids = NULL;
    size_t n = 0;
    sd_bus_message_read_array(q, 'i', &ids, &n);
    sd_bus_message *m = NULL;
    int r = sd_bus_message_new_method_return(q, &m);
    if (r < 0) return r;
    sd_bus_message_open_container(m, 'a', "(ia{sv})");
    int count = (int)(n / 4);
    // An empty list asks for all of them.
    for (int i = 0; count ? i < count : i == 0 || item(i).there; i++) {
        int32_t id = count ? ((const int32_t *)ids)[i] : i;
        if (id && !item(id).there) continue;
        sd_bus_message_open_container(m, 'r', "ia{sv}");
        sd_bus_message_append(m, "i", id);
        put_props(m, id);
        sd_bus_message_close_container(m);
    }
    sd_bus_message_close_container(m);
    r = sd_bus_send(NULL, m, NULL);
    sd_bus_message_unref(m);
    return r < 0 ? r : 1;
}

static void clicked(int32_t id, const char *what) { Item it = item(id); if (!strcmp(what, "clicked") && it.id[0]) post(fmt("menu %s", it.id)); }
static int menu_event(sd_bus_message *q, void *u, sd_bus_error *e) {
    (void)u; (void)e;
    int32_t id = 0;
    const char *what = "";
    if (sd_bus_message_read(q, "is", &id, &what) >= 0) clicked(id, what);
    return sd_bus_reply_method_return(q, "");
}
static int menu_events(sd_bus_message *q, void *u, sd_bus_error *e) {
    (void)u; (void)e;
    if (sd_bus_message_enter_container(q, 'a', "(isvu)") >= 0)
        while (sd_bus_message_enter_container(q, 'r', "isvu") > 0) {
            int32_t id = 0;
            const char *what = "";
            if (sd_bus_message_read(q, "is", &id, &what) >= 0) clicked(id, what);
            sd_bus_message_skip(q, "vu");
            sd_bus_message_exit_container(q);
        }
    return sd_bus_reply_method_return(q, "ai", 0);
}
static int menu_about(sd_bus_message *q, void *u, sd_bus_error *e) { (void)u; (void)e; return sd_bus_reply_method_return(q, "b", 0); }
static int menu_abouts(sd_bus_message *q, void *u, sd_bus_error *e) { (void)u; (void)e; return sd_bus_reply_method_return(q, "aiai", 0, 0); }
static int say_settings(sd_bus_message *q, void *u, sd_bus_error *e) { (void)u; (void)e; post(strdup("menu options")); return sd_bus_reply_method_return(q, ""); }
static int say_nothing(sd_bus_message *q, void *u, sd_bus_error *e) { (void)u; (void)e; return sd_bus_reply_method_return(q, ""); }

static int prop_text(sd_bus *b, const char *path, const char *iface, const char *name, sd_bus_message *m, void *u, sd_bus_error *e) {
    (void)b; (void)path; (void)iface; (void)u; (void)e;
    static const char *const all[][2] = { { "Category", "ApplicationStatus" }, { "Id", "macrophage" }, { "Title", "macrophage" }, { "Status", "Active" }, { "IconName", "" }, { "TextDirection", "ltr" } };
    for (size_t i = 0; i < sizeof all / sizeof *all; i++) if (!strcmp(all[i][0], name)) return sd_bus_message_append(m, "s", iface[4] == 'c' && !strcmp(name, "Status") ? "normal" : all[i][1]);
    return -ENOENT;
}
static int prop_other(sd_bus *b, const char *path, const char *iface, const char *name, sd_bus_message *m, void *u, sd_bus_error *e) {
    (void)b; (void)path; (void)iface; (void)u; (void)e;
    if (!strcmp(name, "Menu")) return sd_bus_message_append(m, "o", "/MenuBar");
    if (!strcmp(name, "ItemIsMenu")) return sd_bus_message_append(m, "b", 1);
    if (!strcmp(name, "Version")) return sd_bus_message_append(m, "u", 3);
    return sd_bus_message_append(m, "as", 0);
}

// The same outline as in the Mac's menu bar, in white. Ubuntu's top bar is dark.
static int prop_icon(sd_bus *b, const char *path, const char *iface, const char *name, sd_bus_message *m, void *u, sd_bus_error *e) {
    (void)b; (void)path; (void)iface; (void)name; (void)u; (void)e;
    enum { N = 44 };
    static uint8_t px[N * N * 4];
    for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
        int hit = 0;
        for (int k = 0; k < 16; k++) {
            double qx = (x + (k % 4 + 0.5) / 4) * 18 / N, qy = 18 - (y + (k / 4 + 0.5) / 4) * 18 / N, a = atan2(qy - 9, qx - 9);
            bool body = hypot(qx - 9, qy - 9) < 6.7 + 0.9 * sin(a * 5) + 0.5 * sin(a * 3 + 1);
            bool hole = hypot((qx - 8.4) / 2.8, (qy - 8.9) / 2.3) < 1 || hypot(qx - 12.3, qy - 11.9) < 0.9;
            hit += body && !hole;
        }
        uint8_t *p = px + (y * N + x) * 4;
        p[0] = (uint8_t)(hit * 255 / 16);
        p[1] = p[2] = p[3] = 242;
    }
    int r = sd_bus_message_open_container(m, 'a', "(iiay)");
    r = sd_bus_message_open_container(m, 'r', "iiay");
    r = sd_bus_message_append(m, "ii", N, N);
    r = sd_bus_message_append_array(m, 'y', px, sizeof px);
    r = sd_bus_message_close_container(m);
    r = sd_bus_message_close_container(m);
    return r;
}

static const sd_bus_vtable kItem[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_PROPERTY("Category", "s", prop_text, 0, 0), SD_BUS_PROPERTY("Id", "s", prop_text, 0, 0), SD_BUS_PROPERTY("Title", "s", prop_text, 0, 0),
    SD_BUS_PROPERTY("Status", "s", prop_text, 0, 0), SD_BUS_PROPERTY("IconName", "s", prop_text, 0, 0), SD_BUS_PROPERTY("IconPixmap", "a(iiay)", prop_icon, 0, 0),
    SD_BUS_PROPERTY("Menu", "o", prop_other, 0, 0), SD_BUS_PROPERTY("ItemIsMenu", "b", prop_other, 0, 0),
    SD_BUS_METHOD("Activate", "ii", "", say_settings, SD_BUS_VTABLE_UNPRIVILEGED), SD_BUS_METHOD("SecondaryActivate", "ii", "", say_nothing, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("ContextMenu", "ii", "", say_nothing, SD_BUS_VTABLE_UNPRIVILEGED), SD_BUS_METHOD("Scroll", "is", "", say_nothing, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END
};
static const sd_bus_vtable kMenu[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_PROPERTY("Version", "u", prop_other, 0, 0), SD_BUS_PROPERTY("TextDirection", "s", prop_text, 0, 0), SD_BUS_PROPERTY("Status", "s", prop_text, 0, 0), SD_BUS_PROPERTY("IconThemePath", "as", prop_other, 0, 0),
    SD_BUS_METHOD("GetLayout", "iias", "u(ia{sv}av)", menu_layout, SD_BUS_VTABLE_UNPRIVILEGED), SD_BUS_METHOD("GetGroupProperties", "aias", "a(ia{sv})", menu_group, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Event", "isvu", "", menu_event, SD_BUS_VTABLE_UNPRIVILEGED), SD_BUS_METHOD("EventGroup", "a(isvu)", "ai", menu_events, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("AboutToShow", "i", "b", menu_about, SD_BUS_VTABLE_UNPRIVILEGED), SD_BUS_METHOD("AboutToShowGroup", "ai", "aiai", menu_abouts, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("LayoutUpdated", "ui", 0),
    SD_BUS_VTABLE_END
};
// Files picked in the menu of a right-click, from a second copy that was started for them.
static int say_files(sd_bus_message *q, void *u, sd_bus_error *e) {
    (void)u; (void)e;
    const char *path;
    int r = sd_bus_message_enter_container(q, 'a', "s");
    while (r >= 0 && (r = sd_bus_message_read(q, "s", &path)) > 0) if (*path == '/') post(fmt("feed %s", path));
    post(strdup("fed"));
    return r < 0 ? r : sd_bus_reply_method_return(q, "");
}
static const sd_bus_vtable kApp[] = { SD_BUS_VTABLE_START(0), SD_BUS_METHOD("Shrink", "as", "", say_files, SD_BUS_VTABLE_UNPRIVILEGED), SD_BUS_METHOD("Settings", "", "", say_settings, SD_BUS_VTABLE_UNPRIVILEGED), SD_BUS_VTABLE_END };

static void show_icon(void) { sd_bus_call_method_async(g_bus, NULL, "org.kde.StatusNotifierWatcher", "/StatusNotifierWatcher", "org.kde.StatusNotifierWatcher", "RegisterStatusNotifierItem", NULL, NULL, "s", BUS); }
// The top bar can start after this program, or start again.
static int on_owner(sd_bus_message *m, void *u, sd_bus_error *e) { (void)u; (void)e; const char *n, *was, *is; if (sd_bus_message_read(m, "sss", &n, &was, &is) >= 0 && *is) show_icon(); return 0; }

// Only one Macrophage at a time. Opening it again shows the settings of the one that runs.
static bool start_bus(void) {
    if (sd_bus_open_user(&g_bus) < 0) { g_bus = NULL; return true; }
    if (sd_bus_request_name(g_bus, BUS, 0) < 0) {
        sd_bus_call_method(g_bus, BUS, "/", BUS, "Settings", NULL, NULL, "");
        return false;
    }
    sd_bus_add_object_vtable(g_bus, NULL, "/", BUS, kApp, NULL);
    sd_bus_add_object_vtable(g_bus, NULL, "/StatusNotifierItem", "org.kde.StatusNotifierItem", kItem, NULL);
    sd_bus_add_object_vtable(g_bus, NULL, "/MenuBar", "com.canonical.dbusmenu", kMenu, NULL);
    sd_bus_add_match_async(g_bus, NULL, "type='signal',sender='org.freedesktop.DBus',member='NameOwnerChanged',arg0='org.kde.StatusNotifierWatcher'", on_owner, NULL, NULL);
    show_icon();
    return true;
}

// Gives files to the Macrophage that runs already. 0 when there is none.
int32_t mg_hand(const uint8_t *p, size_t n) {
    sd_bus *b = NULL;
    sd_bus_message *m = NULL;
    char *all = calloc(n + 1, 1);
    memcpy(all, p, n);
    bool took = n && sd_bus_open_user(&b) >= 0 && sd_bus_message_new_method_call(b, &m, BUS, "/", BUS, "Shrink") >= 0 && sd_bus_message_open_container(m, 'a', "s") >= 0;
    for (size_t i = 0; took && i < n; i += strlen(all + i) + 1) {
        char *whole = realpath(all + i, NULL);
        took = sd_bus_message_append(m, "s", whole ? whole : all + i) >= 0;
        free(whole);
    }
    took = took && sd_bus_message_close_container(m) >= 0 && sd_bus_call(b, m, 5000000, NULL, NULL) >= 0;
    sd_bus_message_unref(m);
    sd_bus_flush_close_unref(b);
    free(all);
    return took;
}

static void run(const char *a, const char *b) { pid_t p; posix_spawnp(&p, a, NULL, NULL, (char *[]){ (char *)a, (char *)b, NULL }, environ); }

static int chosen(sd_bus_message *m, void *u, sd_bus_error *e) {
    (void)u; (void)e;
    uint32_t code = 1;
    if (sd_bus_message_read(m, "u", &code) < 0 || code || sd_bus_message_enter_container(m, 'a', "{sv}") < 0) return 0;
    while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
        const char *key = "", *uri = NULL;
        sd_bus_message_read(m, "s", &key);
        if (!strcmp(key, "uris")) {
            sd_bus_message_enter_container(m, 'v', "as");
            sd_bus_message_enter_container(m, 'a', "s");
            if (sd_bus_message_read(m, "s", &uri) > 0) { char *p = from_uri(uri, strlen(uri)); if (p) { post(fmt("into %s", p)); free(p); } }
            return 0;
        }
        sd_bus_message_skip(m, "v");
        sd_bus_message_exit_container(m);
    }
    return 0;
}

static void choose(void) {
    static unsigned turn;
    char me[128], path[256], token[32];
    const char *name = NULL;
    if (sd_bus_get_unique_name(g_bus, &name) < 0) return;
    snprintf(me, sizeof me, "%s", name + 1);
    for (char *p = me; *p; p++) if (*p == '.') *p = '_';
    snprintf(token, sizeof token, "macrophage%u", turn++);
    snprintf(path, sizeof path, "/org/freedesktop/portal/desktop/request/%s/%s", me, token);
    sd_bus_match_signal_async(g_bus, NULL, "org.freedesktop.portal.Desktop", path, "org.freedesktop.portal.Request", "Response", chosen, NULL, NULL);
    sd_bus_call_method_async(g_bus, NULL, "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop", "org.freedesktop.portal.FileChooser", "OpenFile", NULL, NULL, "ssa{sv}", "", "Save results here", 2, "handle_token", "s", token, "directory", "b", 1);
}

static void obey(char *o) {
    if (!strcmp(o, "copy")) xcb_set_selection_owner(g_x, g_win, g_atom[A_CLIPBOARD], XCB_CURRENT_TIME);
    else if (!strcmp(o, "uncopy")) {
        xcb_get_selection_owner_reply_t *r = xcb_get_selection_owner_reply(g_x, xcb_get_selection_owner(g_x, g_atom[A_CLIPBOARD]), NULL);
        if (r && r->owner == g_win) xcb_set_selection_owner(g_x, 0, g_atom[A_CLIPBOARD], XCB_CURRENT_TIME);
        free(r);
    }
    else if (!strncmp(o, "open ", 5)) run("xdg-open", o + 5);
    else if (!g_bus) return;
    else if (!strcmp(o, "menu")) sd_bus_emit_signal(g_bus, "/MenuBar", "com.canonical.dbusmenu", "LayoutUpdated", "ui", ++g_menu_turn, 0);
    else if (!strcmp(o, "choose")) choose();
    else if (!strncmp(o, "reveal ", 7)) {
        char *u = to_uri(o + 7);
        sd_bus_call_method_async(g_bus, NULL, "org.freedesktop.FileManager1", "/org/freedesktop/FileManager1", "org.freedesktop.FileManager1", "ShowItems", NULL, NULL, "ass", 1, u, "");
        free(u);
    }
}

void mg_menu(const uint8_t *p, size_t n) { pthread_mutex_lock(&g_mu); free(g_menu); g_menu = text(p, n); pthread_mutex_unlock(&g_mu); order(strdup("menu")); }
void mg_choose(void) { order(strdup("choose")); }
void mg_reveal(const uint8_t *p, size_t n) { order(fmt("reveal %.*s", (int)n, p)); }
static void make_dirs(const char *path) { char *s = strdup(path); for (char *p = s + 1; *p; p++) if (*p == '/') { *p = 0; mkdir(s, 0755); *p = '/'; } mkdir(s, 0755); free(s); }
void mg_open(const uint8_t *p, size_t n) { char *s = text(p, n); make_dirs(s); order(fmt("open %s", s)); free(s); }

// ---- This file's own thread ----

// For tests: lines written to the file named by MG_EVENTS arrive as events. MG_FOLDER is the
// screenshot folder, MG_HOVER puts the pointer on the cell and on that button, MG_BUTTON holds one down.
static void read_events(void) {
    const char *name = getenv("MG_EVENTS");
    FILE *f = name ? fopen(name, "r") : NULL;
    char line[8192];
    if (!f) return;
    while (fgets(line, sizeof line, f)) { line[strcspn(line, "\n")] = 0; if (*line) post(strdup(line)); }
    fclose(f);
    unlink(name);
}

static _Atomic int g_drags;
void mg_drags(int32_t on) { atomic_store(&g_drags, on); }

static void button_down(xcb_button_press_event_t *b) {
    if (b->detail == 3 || (b->detail == 1 && b->state & XCB_MOD_MASK_CONTROL)) { post(strdup("options")); return; }
    if (b->detail != 1) return;
    int x, y;
    to_points(b->root_x, b->root_y, &x, &y);
    pthread_mutex_lock(&g_mu);
    // The card grows under the pointer, so a quick hand may hold any part of it: all of it can be
    // dragged out, and a button counts only when it is let go without having moved.
    int k = place_at((float)x, (float)y);
    const char *one = k ? g_row[k - 1] : NULL;
    // In a row, which file it is gets settled now too.
    free(g_out.held);
    g_out.held = one ? *one ? strdup(one) : NULL : g_result ? strdup(g_result) : NULL;
    bool tap = in(g_button_box, (float)x, (float)y) || (one && !*one), pic = !one && g_result && in(g_result_box, (float)x, (float)y);
    bool card = tap || pic || (g_result && in(g_card_box, (float)x, (float)y));
    g_moved = !card;
    pthread_mutex_unlock(&g_mu);
    g_out.armed = card; g_out.tap = tap; g_out.pic = pic && !tap;
    if (card && g_wayland) {
        // At once, because the next frame may be too late. See mg_pose.
        atomic_store(&g_hold_until, UINT64_MAX);
        xcb_rectangle_t all = { 0, 0, (uint16_t)g_pw, (uint16_t)g_ph };
        xcb_shape_rectangles(g_x, XCB_SHAPE_SO_SET, XCB_SHAPE_SK_INPUT, XCB_CLIP_ORDERING_UNSORTED, g_win, 0, 0, 1, &all);
        xcb_flush(g_x);
        atomic_store(&g_reshape, true);
    }
    g_out.x = b->root_x; g_out.y = b->root_y;
}

static void moved(xcb_motion_notify_event_t *m) {
    int x = m->root_x, y = m->root_y;
    if (g_out.going) { carry_out(x, y, m->time); return; }
    pthread_mutex_lock(&g_mu);
    g_inside = true;
    g_mx = (float)(x - g_px) / g_scale; g_my = (float)(y - g_py) / g_scale;
    bool drag = g_moved && m->state & XCB_BUTTON_MASK_1;
    if (drag) { g_px += x - g_out.x; g_py += y - g_out.y; g_out.x = x; g_out.y = y; move_to(g_px, g_py); }
    pthread_mutex_unlock(&g_mu);
    // A hand that shakes a little while clicking is not dragging.
    if (g_out.armed && g_out.held && hypot(x - g_out.x, y - g_out.y) > 4 * g_scale) start_out(m->time);
}

static void button_up(xcb_button_release_event_t *b) {
    if (b->detail != 1) return;
    atomic_store(&g_hold_until, 0);
    pthread_mutex_lock(&g_mu);
    g_moved = false;
    pthread_mutex_unlock(&g_mu);
    if (g_out.going) {
        if (g_ghost) xcb_unmap_window(g_x, g_ghost);
        if (g_out.to && g_out.sure) { tell(g_out.to, A_DROP, 0, b->time, 0, 0); g_out.dropped = true; g_out.since = now_ms(); xcb_ungrab_pointer(g_x, XCB_CURRENT_TIME); }
        else { if (g_out.to) tell(g_out.to, A_LEAVE, 0, 0, 0, 0); end_out("back"); }
    } else if (g_out.armed) {
        g_out.armed = false;
        if (g_out.tap || g_out.pic) post(strdup(g_out.tap ? "tap" : "dismiss"));
    }
}

static void message(xcb_client_message_event_t *m) {
    uint32_t *d = m->data.data32;
    if (m->type == g_atom[A_ENTER]) { g_landing = false; g_source = d[0]; g_source_files = g_source != g_win && offers_files(m); }
    else if (m->type == g_atom[A_POSITION] && d[0] == g_source) {
        to_points((int16_t)(d[2] >> 16), (int16_t)(d[2] & 0xffff), &g_drop_x, &g_drop_y);
        tell(g_source, A_STATUS, g_source_files ? 3 : 0, 0, 0, g_source_files ? g_atom[A_COPY] : 0);
        if (g_source_files) { set_over(true); post(fmt("over %d %d", g_drop_x, g_drop_y)); }
    // Ubuntu's desktop also says this right after a drop, when the file is still on its way.
    } else if (m->type == g_atom[A_LEAVE] && d[0] == g_source) {
        if (g_landing) return;
        set_over(false); post(strdup("out")); g_source = 0; }
    else if (m->type == g_atom[A_DROP] && d[0] == g_source) {
        g_drop_time = d[2];
        g_landing = g_source_files;
        if (g_source_files) xcb_convert_selection(g_x, g_win, g_atom[A_DND], g_atom[A_URIS], g_atom[A_PROP], g_drop_time);
        else tell(g_source, A_FINISHED, 0, 0, 0, 0);
    } else if (m->type == g_atom[A_STATUS] && g_out.going && (d[0] == g_out.to || g_out.hidden)) g_out.sure = d[1] & 1;
    else if (m->type == g_atom[A_FINISHED] && g_out.dropped && (d[0] == g_out.to || g_out.hidden)) end_out(g_out.version < 5 || d[1] & 1 ? "taken" : "back");
}

static void selection(xcb_selection_notify_event_t *s) {
    if (s->selection != g_atom[A_DND]) return;
    xcb_get_property_reply_t *r = s->property ? prop(g_win, s->property, true) : NULL;
    if (s->target == g_atom[A_TARGETS]) {
        // Is a drag in another app still going?
        pthread_mutex_lock(&g_mu);
        if (g_drag_since) g_drag_since = r && r->value_len ? now_ms() : 0;
        pthread_mutex_unlock(&g_mu);
    } else if (s->property == g_atom[A_PROP2]) {
        // Only a look at what is being dragged in another app, to come out for pictures alone.
        bool yes = false;
        each_file(r, any_picture, &yes);
        if (yes) { pthread_mutex_lock(&g_mu); g_drag_since = now_ms(); pthread_mutex_unlock(&g_mu); post(strdup("drag")); }
    } else {
        int n = each_file(r, dropped, NULL);
        if (n) post(strdup("all"));
        if (g_source) tell(g_source, A_FINISHED, n > 0, n ? g_atom[A_COPY] : 0, 0, 0);
        set_over(false);
        if (!n) post(strdup("out"));
        g_source = 0;
        g_landing = false;
    }
    free(r);
}

static void handle(xcb_generic_event_t *e) {
    uint8_t t = e->response_type & 0x7f;
    if (t == XCB_BUTTON_PRESS) button_down((void *)e);
    else if (t == XCB_BUTTON_RELEASE) button_up((void *)e);
    else if (t == XCB_MOTION_NOTIFY) moved((void *)e);
    else if (t == XCB_ENTER_NOTIFY || t == XCB_LEAVE_NOTIFY) {
        xcb_enter_notify_event_t *c = (void *)e;
        if (c->mode == XCB_NOTIFY_MODE_GRAB) return;
        pthread_mutex_lock(&g_mu);
        g_inside = t == XCB_ENTER_NOTIFY;
        g_mx = (float)(c->root_x - g_px) / g_scale; g_my = (float)(c->root_y - g_py) / g_scale;
        pthread_mutex_unlock(&g_mu);
    } else if (t == XCB_KEY_PRESS) post(strdup("options"));
    else if (t == XCB_CLIENT_MESSAGE) message((void *)e);
    else if (t == XCB_SELECTION_REQUEST) answer((void *)e, g_out.path);
    else if (t == XCB_SELECTION_NOTIFY) selection((void *)e);
    else if (t == g_fixes_event + XCB_XFIXES_SELECTION_NOTIFY) {
        xcb_xfixes_selection_notify_event_t *s = (void *)e;
        if (s->selection != g_atom[A_DND]) return;
        if (!s->owner) { pthread_mutex_lock(&g_mu); g_drag_since = 0; pthread_mutex_unlock(&g_mu); }
        else if (s->owner != g_win && atomic_load(&g_drags)) xcb_convert_selection(g_x, g_win, g_atom[A_DND], g_atom[A_URIS], g_atom[A_PROP2], s->selection_timestamp);
    }
}

static void *watch_all(void *ctx) {
    (void)ctx;
    for (;;) {
        for (xcb_generic_event_t *e; (e = xcb_poll_for_event(g_x)); free(e)) handle(e);
        if (xcb_connection_has_error(g_x)) { post(strdup("menu quit")); return NULL; }
        for (char *o; (o = pull(&g_orders)); free(o)) obey(o);
        while (g_bus && sd_bus_process(g_bus, NULL) > 0) {}
        // A program that never says it is done must not hold the picture for ever.
        if (g_out.dropped && now_ms() - g_out.since > 5000) end_out("taken");
        xcb_flush(g_x);
        // Asking the bus above may have read events meant for this loop.
        xcb_generic_event_t *e = xcb_poll_for_queued_event(g_x);
        if (e) { handle(e); free(e); continue; }
        uint64_t until = UINT64_MAX;
        read_events();
        int wait = getenv("MG_EVENTS") ? 250 : g_out.dropped ? 500 : -1;
        if (g_bus && sd_bus_get_timeout(g_bus, &until) >= 0 && until != UINT64_MAX) { int64_t left = (int64_t)(until / 1000) - (int64_t)now_ms(); left = MAX(0, left) + 1; if (wait < 0 || left < wait) wait = (int)MIN(left, 60000); }
        int more = g_bus ? sd_bus_get_events(g_bus) : 0;
        struct pollfd f[4] = { { xcb_get_file_descriptor(g_x), POLLIN, 0 }, { g_poke, POLLIN, 0 }, { g_notify, POLLIN, 0 }, { g_bus ? sd_bus_get_fd(g_bus) : -1, (short)MAX(more, 0), 0 } };
        poll(f, 4, wait);
        uint64_t n;
        if (f[1].revents) (void)!read(g_poke, &n, 8);
        if (f[2].revents) { char skip[4096]; while (read(g_notify, skip, sizeof skip) > 0) {} post(strdup("stir")); }
    }
}

// Control+Alt+M. On Wayland it only arrives while an X11 program is in front.
static void grab_key(void) {
    const xcb_setup_t *s = xcb_get_setup(g_x);
    xcb_get_keyboard_mapping_reply_t *m = xcb_get_keyboard_mapping_reply(g_x, xcb_get_keyboard_mapping(g_x, s->min_keycode, (uint8_t)(s->max_keycode - s->min_keycode + 1)), NULL);
    if (!m) return;
    xcb_keysym_t *k = xcb_get_keyboard_mapping_keysyms(m);
    for (int i = 0; i <= s->max_keycode - s->min_keycode; i++) if (k[i * m->keysyms_per_keycode] == 'm')
        for (int l = 0; l < 4; l++) xcb_grab_key(g_x, 1, g_screen->root, (uint16_t)(XCB_MOD_MASK_CONTROL | XCB_MOD_MASK_1 | (l & 1 ? XCB_MOD_MASK_LOCK : 0) | (l & 2 ? XCB_MOD_MASK_2 : 0)), (xcb_keycode_t)(s->min_keycode + i), XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC);
    free(m);
}

// Gives 1 when Macrophage is running already.
int32_t mg_attach(uint64_t host, const uint8_t *code, size_t n) {
    (void)host;
    g_poke = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    g_x = xcb_connect(NULL, NULL);
    if (xcb_connection_has_error(g_x)) return fail("no X11 display. On Wayland this needs XWayland");
    // A copy that was started by another one, as after an update, does not get WAYLAND_DISPLAY. The
    // server knows better.
    xcb_query_extension_reply_t *way = xcb_query_extension_reply(g_x, xcb_query_extension(g_x, 8, "XWAYLAND"), NULL);
    if (way && way->present) g_wayland = true;
    free(way);
    if (!start_bus()) return 1;
    g_screen = xcb_setup_roots_iterator(xcb_get_setup(g_x)).data;
    for (xcb_depth_iterator_t d = xcb_screen_allowed_depths_iterator(g_screen); d.rem; xcb_depth_next(&d))
        if (d.data->depth == 32) for (xcb_visualtype_iterator_t v = xcb_depth_visuals_iterator(d.data); v.rem && !g_visual; xcb_visualtype_next(&v)) if (v.data->_class == XCB_VISUAL_CLASS_TRUE_COLOR) g_visual = v.data->visual_id;
    if (!g_visual) return fail("this display has no see-through windows");
    for (int i = 0; i < A_MANY; i++) { xcb_intern_atom_reply_t *a = xcb_intern_atom_reply(g_x, xcb_intern_atom(g_x, 0, (uint16_t)strlen(kAtoms[i]), kAtoms[i]), NULL); g_atom[i] = a ? a->atom : 0; free(a); }
    g_colors = xcb_generate_id(g_x);
    xcb_create_colormap(g_x, XCB_COLORMAP_ALLOC_NONE, g_colors, g_screen->root, g_visual);
    if (start_gpu((const char *)code, n)) return -1;
    g_win = new_window(1, 1, XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_BUTTON_RELEASE | XCB_EVENT_MASK_POINTER_MOTION | XCB_EVENT_MASK_ENTER_WINDOW | XCB_EVENT_MASK_LEAVE_WINDOW);
    uint32_t five = 5;
    xcb_change_property(g_x, XCB_PROP_MODE_REPLACE, g_win, g_atom[A_AWARE], XCB_ATOM_ATOM, 32, 1, &five);
    g_gc = xcb_generate_id(g_x);
    xcb_create_gc(g_x, g_gc, g_win, 0, NULL);
    const xcb_query_extension_reply_t *fx = xcb_get_extension_data(g_x, &xcb_xfixes_id);
    if (fx && fx->present) {
        free(xcb_xfixes_query_version_reply(g_x, xcb_xfixes_query_version(g_x, 5, 0), NULL));
        g_fixes_event = fx->first_event;
        xcb_xfixes_select_selection_input(g_x, g_win, g_atom[A_DND], XCB_XFIXES_SELECTION_EVENT_MASK_SET_SELECTION_OWNER | XCB_XFIXES_SELECTION_EVENT_MASK_SELECTION_WINDOW_DESTROY | XCB_XFIXES_SELECTION_EVENT_MASK_SELECTION_CLIENT_CLOSE);
    }
    grab_key();
    xcb_flush(g_x);
    if (g_notify < 0) g_notify = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    pthread_t t;
    return pthread_create(&t, NULL, watch_all, NULL) ? fail("no thread") : 0;
}

// ---- Folders and files ----

static const char *home(void) { const char *h = getenv("HOME"); return h ? h : "/"; }

// The Pictures folder, which has another name in other languages.
static char *pictures(void) {
    const char *c = getenv("XDG_CONFIG_HOME");
    char *at = c && *c ? fmt("%s/user-dirs.dirs", c) : fmt("%s/.config/user-dirs.dirs", home()), line[1024], *out = NULL;
    FILE *f = fopen(at, "r");
    free(at);
    while (f && fgets(line, sizeof line, f)) {
        char *q = strstr(line, "XDG_PICTURES_DIR=\""), *end;
        if (q != line || !(end = strrchr(q + 18, '"'))) continue;
        *end = 0;
        free(out);
        out = !strncmp(q + 18, "$HOME", 5) ? fmt("%s%s", home(), q + 23) : strdup(q + 18);
    }
    if (f) fclose(f);
    return out ? out : fmt("%s/Pictures", home());
}

// Ubuntu's own screenshots go to Pictures/Screenshots, which only exists after the first one.
int64_t mg_folder(uint8_t *out, size_t cap) {
    if (getenv("MG_FOLDER")) return give(getenv("MG_FOLDER"), out, cap);
    char *p = pictures(), *s = fmt("%s/Screenshots", p);
    make_dirs(s);
    int64_t n = give(s, out, cap);
    free(p); free(s);
    return n;
}

int64_t mg_fonts(uint8_t *out, size_t cap) {
    char exe[4096];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    exe[MAX(n, 0)] = 0;
    char *slash = strrchr(exe, '/');
    if (slash) *slash = 0;
    char *beside = fmt("%s/fonts", exe), *shared = fmt("%s/../share/macrophage/fonts", exe);
    int64_t r = give(access(beside, R_OK) ? shared : beside, out, cap);
    free(beside); free(shared);
    return r;
}

// The package brings a part for Files that puts the line in its menu, see linux/files_menu.c. A copy that has
// only updated itself cannot add that, and leaves a script instead, which Files shows under "Scripts".
#define IN_FILES "/usr/lib/x86_64-linux-gnu/nautilus/extensions-4/libnautilus-macrophage.so"
int32_t mg_offer(int32_t on) {
    const char *d = getenv("XDG_DATA_HOME");
    char *dir = d && *d ? fmt("%s/nautilus/scripts", d) : fmt("%s/.local/share/nautilus/scripts", home()), *at = fmt("%s/Shrink with macrophage", dir);
    bool part = !access(IN_FILES, R_OK);
    int32_t r = on ? part ? 1 : 2 : 0;
    if (r != 2) unlink(at);
    else {
        char exe[4096];
        ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
        exe[MAX(n, 0)] = 0;
        make_dirs(dir);
        int fd = open(at, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0755);
        FILE *f = fd >= 0 ? fdopen(fd, "w") : NULL;
        if (f) {
            fprintf(f, "#!/bin/sh\n# Made by macrophage. Its settings take this away again, under \"catch\".\nset -f\nIFS='\n'\nexec '%s' --shrink $NAUTILUS_SCRIPT_SELECTED_FILE_PATHS\n", access("/usr/bin/macrophage", X_OK) ? exe : "/usr/bin/macrophage");
            fclose(f);
        } else r = 0;
    }
    free(dir); free(at);
    return r;
}

int32_t mg_watch(const uint8_t *p, size_t n) {
    if (g_notify < 0) g_notify = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (g_watched >= 0) inotify_rm_watch(g_notify, g_watched);
    g_watched = -1;
    if (!n) return 0;
    char *s = text(p, n);
    g_watched = inotify_add_watch(g_notify, s, IN_CREATE | IN_CLOSE_WRITE | IN_MOVED_TO | IN_DELETE_SELF | IN_MOVE_SELF | IN_ONLYDIR);
    free(s);
    return g_watched >= 0 ? 0 : -1;
}

// Linux does not mark screenshots. The folder is only for them, so every picture made just now counts.
int32_t mg_shot(const uint8_t *p, size_t n) {
    char *path = text(p, n);
    struct statx st;
    int bad = statx(AT_FDCWD, path, 0, STATX_BTIME | STATX_MTIME | STATX_TYPE, &st);
    free(path);
    if (bad || !S_ISREG(st.stx_mode)) return 0;
    int64_t born = st.stx_mask & STATX_BTIME ? st.stx_btime.tv_sec : st.stx_mtime.tv_sec;
    return time(NULL) - born <= 300;
}

// Where each file went that this app put in the Trash, so that undo can bring it back.
typedef struct Gone { struct Gone *next; char *from, *to, *info; } Gone;
static Gone *g_gone;

// The Trash that belongs to the disk a file is on, by the freedesktop.org rules.
static char *trash_for(const char *path) {
    const char *d = getenv("XDG_DATA_HOME");
    char *own = d && *d ? fmt("%s/Trash", d) : fmt("%s/.local/share/Trash", home());
    make_dirs(own);
    struct stat f, t;
    if (stat(path, &f) || (!stat(own, &t) && f.st_dev == t.st_dev)) return own;
    free(own);
    char *top = strdup(path);
    for (char *cut; (cut = strrchr(top, '/')) && cut != top;) { *cut = 0; if (stat(top, &t) || t.st_dev != f.st_dev) { *cut = '/'; break; } }
    char *out = fmt("%s/.Trash-%d", top, (int)getuid());
    free(top);
    mkdir(out, 0700);
    return out;
}

int32_t mg_trash(const uint8_t *p, size_t n) {
    char *path = text(p, n), *can = trash_for(path), *files = fmt("%s/files", can), *infos = fmt("%s/info", can), *slash = strrchr(path, '/'), when[32];
    const char *name = slash ? slash + 1 : path;
    mkdir(files, 0700); mkdir(infos, 0700);
    time_t t = time(NULL);
    struct tm tm;
    strftime(when, sizeof when, "%Y-%m-%dT%H:%M:%S", localtime_r(&t, &tm));
    int32_t r = -1;
    for (int i = 0; i < 1000 && r; i++) {
        char *to = i ? fmt("%s/%d %s", files, i + 1, name) : fmt("%s/%s", files, name), *info = i ? fmt("%s/%d %s.trashinfo", infos, i + 1, name) : fmt("%s/%s.trashinfo", infos, name);
        int fd = open(info, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        bool taken = fd < 0 && errno == EEXIST;
        if (fd >= 0) {
            char *uri = to_uri(path);
            dprintf(fd, "[Trash Info]\nPath=%s\nDeletionDate=%s\n", uri + 7, when);
            free(uri);
            close(fd);
            taken = !access(to, F_OK);
            if (!taken && !rename(path, to)) { Gone *g = malloc(sizeof *g); *g = (Gone){ g_gone, strdup(path), strdup(to), strdup(info) }; g_gone = g; r = 0; }
            else unlink(info);
        }
        free(to); free(info);
        if (!taken) break;
    }
    free(path); free(can); free(files); free(infos);
    return r;
}

int32_t mg_untrash(const uint8_t *p, size_t n) {
    char *path = text(p, n);
    int32_t r = access(path, F_OK) ? -1 : 0;
    for (Gone **g = &g_gone; *g; g = &(*g)->next) {
        if (strcmp((*g)->from, path)) continue;
        Gone *it = *g;
        // Never overwrites: it fails if there is a new file under the old name.
        r = renameat2(AT_FDCWD, it->to, AT_FDCWD, path, RENAME_NOREPLACE) ? -1 : 0;
        if (!r) { unlink(it->info); *g = it->next; free(it->from); free(it->to); free(it->info); free(it); }
        break;
    }
    free(path);
    return r;
}

int32_t mg_login(int32_t on) {
    const char *c = getenv("XDG_CONFIG_HOME");
    char *dir = c && *c ? fmt("%s/autostart", c) : fmt("%s/.config/autostart", home()), *at = fmt("%s/macrophage.desktop", dir), exe[4096];
    if (on == 1) {
        ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
        exe[MAX(n, 0)] = 0;
        // A newer copy in the home folder is replaced by the next one. The installed program finds it.
        if (strstr(exe, "/macrophage/versions/")) strcpy(exe, "/usr/bin/macrophage");
        make_dirs(dir);
        FILE *f = fopen(at, "w");
        if (f) { fprintf(f, "[Desktop Entry]\nType=Application\nName=macrophage\nExec=\"%s\"\nX-GNOME-Autostart-enabled=true\n", exe); fclose(f); }
    }
    if (on == 0) unlink(at);
    int32_t is = !access(at, F_OK);
    free(dir); free(at);
    return is;
}

// ---- HEIC, the photos of an iPhone ----

// Ubuntu's own libheif reads them. It is looked up when the first one comes, so that the app starts
// without it. These are the parts of its interface that are used; they have not changed since 1.4.
typedef struct { int code, sub; const char *message; } HeifError;
typedef struct { uint8_t version, as_stored; void *start, *step, *end, *ctx; uint8_t to_8_bits; } HeifHow;
enum { HEIF_NO_READER = 4, HEIF_RGB = 1, HEIF_RGBA = 11, HEIF_INTERLEAVED = 10 };
#define HEIF_CALLS(X) \
    X(void *, context_alloc, (void)) X(void, context_free, (void *)) \
    X(HeifError, context_read_from_memory_without_copy, (void *, const void *, size_t, const void *)) \
    X(HeifError, context_get_primary_image_handle, (void *, void **)) X(void, image_handle_release, (const void *)) \
    X(int, image_handle_get_width, (const void *)) X(int, image_handle_get_height, (const void *)) \
    X(size_t, image_handle_get_raw_color_profile_size, (const void *)) X(HeifError, image_handle_get_raw_color_profile, (const void *, void *)) \
    X(HeifHow *, decoding_options_alloc, (void)) X(void, decoding_options_free, (HeifHow *)) \
    X(HeifError, decode_image, (const void *, void **, int, int, const HeifHow *)) X(void, image_release, (const void *)) \
    X(int, image_get_width, (const void *, int)) X(int, image_get_height, (const void *, int)) \
    X(const uint8_t *, image_get_plane_readonly, (const void *, int, int *))
#define HEIF_DECLARE(R, name, args) static R (*heif_##name) args;
HEIF_CALLS(HEIF_DECLARE)
static bool g_heif;
static void find_heif(void) {
    void *so = dlopen("libheif.so.1", RTLD_NOW | RTLD_LOCAL);
    HeifError (*init)(void *) = so ? (HeifError (*)(void *))dlsym(so, "heif_init") : NULL;
    g_heif = so != NULL;
#define HEIF_FIND(R, name, args) if (so && !(heif_##name = (R (*) args)dlsym(so, "heif_" #name))) g_heif = false;
    HEIF_CALLS(HEIF_FIND)
    // Newer ones load their readers here, older ones have them built in.
    if (g_heif && init) init(NULL);
}

typedef struct { uint8_t *px, *icc; size_t n, m; } Photo;

uint64_t mg_photo_open(const uint8_t *p, size_t n, uint64_t most, uint32_t *about, size_t an) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, find_heif);
    if (an < 4) return 0;
    about[0] = g_heif ? 0 : 2;
    if (!g_heif) return 0;
    void *ctx = heif_context_alloc(), *one = NULL, *img = NULL;
    HeifHow *how = NULL;
    Photo *out = NULL;
    if (heif_context_read_from_memory_without_copy(ctx, p, n, NULL).code || heif_context_get_primary_image_handle(ctx, &one).code) goto end;
    int w = heif_image_handle_get_width(one), h = heif_image_handle_get_height(one), row = 0;
    if (w < 1 || h < 1 || (uint64_t)w * (uint64_t)h > most) goto end;
    how = heif_decoding_options_alloc();
    if (how && how->version >= 2) how->to_8_bits = 1;
    HeifError e = heif_decode_image(one, &img, HEIF_RGB, HEIF_RGBA, how);
    if (e.code) { if (e.code == HEIF_NO_READER) about[0] = 1; goto end; }
    // It comes upright: libheif has turned and cut it as the file says.
    w = heif_image_get_width(img, HEIF_INTERLEAVED); h = heif_image_get_height(img, HEIF_INTERLEAVED);
    const uint8_t *from = heif_image_get_plane_readonly(img, HEIF_INTERLEAVED, &row);
    if (!from || w < 1 || h < 1 || row < w * 4 || (uint64_t)w * (uint64_t)h > most) goto end;
    out = calloc(1, sizeof *out);
    out->n = (size_t)w * (size_t)h * 4;
    out->px = malloc(out->n);
    if (!out->px) { free(out); out = NULL; goto end; }
    for (int y = 0; y < h; y++) memcpy(out->px + (size_t)y * (size_t)w * 4, from + (size_t)y * (size_t)row, (size_t)w * 4);
    size_t m = heif_image_handle_get_raw_color_profile_size(one);
    if (m && m < 4000000 && (out->icc = malloc(m)) && !heif_image_handle_get_raw_color_profile(one, out->icc).code) out->m = m;
    about[0] = (uint32_t)w; about[1] = (uint32_t)h; about[2] = 1; about[3] = (uint32_t)out->m;
end:
    if (how) heif_decoding_options_free(how);
    if (img) heif_image_release(img);
    if (one) heif_image_handle_release(one);
    heif_context_free(ctx);
    return (uint64_t)(uintptr_t)out;
}

void mg_photo_take(uint64_t photo, uint8_t *px, size_t n, uint8_t *icc, size_t m) {
    Photo *o = (Photo *)(uintptr_t)photo;
    if (o->n) memcpy(px, o->px, MIN(n, o->n));
    if (o->m) memcpy(icc, o->icc, MIN(m, o->m));
    free(o->px); free(o->icc); free(o);
}
