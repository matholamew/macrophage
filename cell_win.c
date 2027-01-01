// The Windows part: the cell's own see-through window, files dragged in and out, the clipboard, the
// icon by the clock, the shortcut key, the Recycle Bin, and what wakes the app. Everything else is
// Blood. The cell is drawn off screen by Direct3D 11 and handed to Windows as a layered window, so
// clicks beside the cell reach whatever is under it.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <math.h>
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wincodec.h>

extern void blood_win_wake_ui(void);
extern void *blood_win_hwnd_for_host(uint64_t host);
extern uint32_t blood_win_set_window_opacity(void *hwnd, float alpha);

#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define MIN(a, b) ((a) < (b) ? (a) : (b))

typedef struct { float x, y, w, h; } Box;

// g_mu guards everything that both the app's thread and this file's own thread touch. Never call
// anything that talks to a window while holding it.
static SRWLOCK g_mu = SRWLOCK_INIT;
static void lock(void) { AcquireSRWLockExclusive(&g_mu); }
static void unlock(void) { ReleaseSRWLockExclusive(&g_mu); }
static char g_why[400];
static volatile LONG64 g_frames;

static int32_t fail(const char *why, HRESULT hr) { snprintf(g_why, sizeof g_why, "%s (%08lx)", why, (unsigned long)hr); return -1; }
static int64_t give(const char *s, uint8_t *out, size_t cap) { size_t n = MIN(strlen(s), cap); memcpy(out, s, n); return (int64_t)n; }

// Blood sees paths as UTF-8 with forward slashes, Windows as UTF-16 with backslashes.
static wchar_t *wide(const uint8_t *p, size_t n) {
    int m = n ? MultiByteToWideChar(CP_UTF8, 0, (const char *)p, (int)n, NULL, 0) : 0;
    wchar_t *w = calloc((size_t)m + 1, sizeof *w);
    if (m) MultiByteToWideChar(CP_UTF8, 0, (const char *)p, (int)n, w, m);
    return w;
}
static wchar_t *wide_path(const uint8_t *p, size_t n) { wchar_t *w = wide(p, n); for (wchar_t *c = w; *c; c++) if (*c == L'/') *c = L'\\'; return w; }
static char *narrow(const wchar_t *w, const char *before) {
    int m = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    size_t k = strlen(before);
    char *s = malloc(k + (size_t)m + 1);
    memcpy(s, before, k);
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s + k, m, NULL, NULL);
    for (char *c = s + k; *c; c++) if (*c == '\\') *c = '/';
    return s;
}

// ---- Lines for Blood ----

typedef struct Line { struct Line *next; char *s; } Line;
static Line *g_events;
static void post_own(char *s) { Line *l = calloc(1, sizeof *l); l->s = s; lock(); Line **to = &g_events; while (*to) to = &(*to)->next; *to = l; unlock(); blood_win_wake_ui(); }
static void post(const char *s) { post_own(_strdup(s)); }
int64_t mg_poll(uint8_t *out, size_t cap) {
    lock();
    Line *l = g_events;
    if (l) g_events = l->next;
    unlock();
    if (!l) return 0;
    int64_t n = give(l->s, out, cap);
    free(l->s); free(l);
    return n;
}
int64_t mg_error(uint8_t *out, size_t cap) { return give(g_why, out, cap); }
uint64_t mg_frames(void) { return (uint64_t)g_frames; }

// ---- What is where ----

enum { TELL_TRAY = WM_APP + 1, TELL_MENU, TELL_COPY, TELL_UNCOPY, TELL_TRASH, TELL_UNTRASH, TELL_CHOOSE, TELL_REVEAL, TELL_OPEN, TELL_SETTINGS };
static const wchar_t kClass[] = L"MacrophageCell";
static HWND g_win, g_labels;           // the cell, and Blood's own window with the labels
static int g_px, g_py, g_pw, g_ph;     // the window, in pixels
static float g_scale = 1;
static int32_t g_corner;
static bool g_replace = true, g_shown, g_over, g_moving, g_carrying, g_drags, g_dragged;
static Box g_result_box, g_button_box, g_card_box;
static wchar_t *g_result;
enum { ROW = 8 };
static wchar_t *g_row[ROW];            // the finished pictures that hang side by side, and "" for "+5"
static int g_row_n;
static Box g_row_box;
static wchar_t *g_held;                // the file that was taken hold of

static bool in(Box b, float x, float y) { return x >= b.x && y >= b.y && x < b.x + b.w && y < b.y + b.h; }
// Which place in the row this is, counting from 1.
static int place_at(float x, float y) { return g_row_n && in(g_row_box, x, y) ? 1 + MIN(g_row_n - 1, (int)((x - g_row_box.x) / g_row_box.w * (float)g_row_n)) : 0; }
static bool left_down(void) { return GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON) < 0; }

void mg_place(int32_t corner) { g_corner = corner; g_replace = true; }
// Puts the cell in its corner of the screen the pointer is on. If it was moved by hand, and neither
// the corner nor the screen changed, it stays where it was put.
static void settle(void) {
    static int32_t had = -1;
    static RECT was;
    POINT p = { 0 };
    MONITORINFO m = { .cbSize = sizeof m };
    GetCursorPos(&p);
    if (!GetMonitorInfoW(MonitorFromPoint(p, MONITOR_DEFAULTTOPRIMARY), &m)) return;
    if (g_corner == had && EqualRect(&was, &m.rcWork)) return;
    had = g_corner; was = m.rcWork;
    lock();
    g_px = g_corner & 1 ? m.rcWork.right - g_pw : m.rcWork.left;
    g_py = g_corner & 2 ? m.rcWork.top : m.rcWork.bottom - g_ph;
    unlock();
}

// Where the cell's window is, and the free part of its screen. Blood counts from the corner of the
// screen in points, but takes that corner itself in pixels, which matters on a second, scaled screen.
int64_t mg_room(uint8_t *out, size_t cap) {
    lock();
    float s = g_scale > 0 ? g_scale : 1;
    RECT c = { g_px, g_py, g_px + g_pw, g_py + g_ph };
    unlock();
    MONITORINFO m = { .cbSize = sizeof m };
    if (!GetMonitorInfoW(MonitorFromRect(&c, MONITOR_DEFAULTTONEAREST), &m)) return 0;
    LONG x = m.rcMonitor.left, y = m.rcMonitor.top;
    RECT w = m.rcWork;
    char t[160];
    snprintf(t, sizeof t, "%d %d %d %d %d %d %d %d",
             (int)(x + (c.left - x) / s), (int)(y + (c.top - y) / s), (int)((c.right - c.left) / s), (int)((c.bottom - c.top) / s),
             (int)(x + (w.left - x) / s), (int)(y + (w.top - y) / s), (int)((w.right - w.left) / s), (int)((w.bottom - w.top) / s));
    return give(t, out, cap);
}

// ---- Drawing ----

static ID3D11Device *g_dev;
static ID3D11DeviceContext *g_ctx;
static ID3D11VertexShader *g_cell_vs, *g_meal_vs;
static ID3D11PixelShader *g_cell_ps, *g_meal_ps;
static ID3D11Buffer *g_frame_buf, *g_param_buf, *g_food_buf;
static ID3D11Texture2D *g_target, *g_back;
static ID3D11RenderTargetView *g_view;
static ID3D11ShaderResourceView *g_pics[3];
static ID3D11SamplerState *g_sampler;
static ID3D11BlendState *g_blend;
static ID3D11RasterizerState *g_raster;
static float g_ratio[3][2];
static HDC g_dc;
static HBITMAP g_dib;
static uint8_t *g_bits;

// What Metal has and HLSL spells another way. The cell itself comes from `cell.blood`.
static const char kPrelude[] =
"#define fract frac\n#define mix lerp\n"
"struct Frame { float2 resolution; float time; float dpr; float2 pointer; float seed; float pad0; };\n"
"struct Params { float2 f_0; float2 f_1; float2 f_2; float2 f_3; float f_4; float f_5; float f_6; float f_7; float f_8; float f_9; };\n"
"cbuffer A : register(b0) { Frame g_f; }; cbuffer B : register(b1) { Params g_p; };\n"
"int _s_add(int a, int b) { return a + b; } int2 _s_add(int2 a, int2 b) { return a + b; }\n"
"float _s_len(float x) { return abs(x); } float _s_len(float2 x) { return length(x); } float _s_len(float3 x) { return length(x); }\n"
"int _s_i32(float x) { return (int)x; } int2 _s_i32(float2 x) { return (int2)x; }\n"
"float4 shader_vs(uint i : SV_VertexID) : SV_Position { return float4(float2((i << 1) & 2, i & 2) * 2.0 - 1.0, 0.0, 1.0); }\n";

// The picture being eaten: it breaks up along a noise pattern with an enzyme-red edge.
static const char kMeal[] =
"cbuffer F : register(b0) { float4 view; float2 at; float half_; float dissolve; float time; float3 pad; };\n"
"Texture2D pic : register(t0); SamplerState s : register(s0); struct V { float4 at : SV_Position; float2 q : TEXCOORD0; };\n"
"float hs(float2 q) { return frac(sin(dot(q, float2(127.1, 311.7))) * 43758.5453); }\n"
"float ns(float2 q) { float2 i = floor(q), f = frac(q); f = f * f * (3.0 - 2.0 * f);\n"
"  return lerp(lerp(hs(i), hs(i + float2(1, 0)), f.x), lerp(hs(i + float2(0, 1)), hs(i + float2(1, 1)), f.x), f.y); }\n"
"V meal_vs(uint id : SV_VertexID) { float2 a = float2(id & 1, id >> 1); float w = dissolve * 0.5 * sin(time * 5.0);\n"
"  float2 e = (a - 0.5) * 2.0 * half_ * view.zw; e = float2(e.x * cos(w) - e.y * sin(w), e.x * sin(w) + e.y * cos(w));\n"
"  float2 k = (at + e) / view.xy * 2.0 - 1.0; V o; o.at = float4(k.x, -k.y, 0, 1); o.q = a; return o; }\n"
"float4 meal_fs(V v) : SV_Target { float2 q = v.q;\n"
"  float4 x = pic.Sample(s, q + dissolve * 0.06 * float2(sin(q.y * 14.0 + time * 4.0), cos(q.x * 14.0 + time * 4.0)));\n"
"  float n = ns(q * 7.0) * 0.65 + ns(q * 19.0) * 0.35, z = dissolve * 1.15 - 0.08;\n"
"  float g = dissolve > 0.001 ? 1.0 - smoothstep(z + 0.03, z + 0.16, n) : 0.0;\n"
"  x.rgb = lerp(x.rgb, float3(0.83, 0.12, 0.42) * x.a, g); return x * smoothstep(z, z + 0.05, n); }\n";

typedef struct { char *p; size_t n; } Text;
static void add(Text *t, const char *s, size_t n) { t->p = realloc(t->p, t->n + n + 1); memcpy(t->p + t->n, s, n); t->n += n; t->p[t->n] = 0; }

// Is there a "float2(" or the like here? Gives how long it is.
static size_t vector_at(const char *s) {
    static const char *const names[] = { "float", "uint", "int" };
    for (int i = 0; i < 3; i++) { size_t k = strlen(names[i]); if (!strncmp(s, names[i], k) && s[k] >= '2' && s[k] <= '4' && s[k + 1] == '(') return k + 2; }
    return 0;
}

// Copies Metal code as HLSL: a constructor with one value becomes a cast, references become plain
// parameters, and words that HLSL does not know go.
static void convert(Text *to, const char *s, const char *end) {
    static const char *const swap[][2] = { { "constant Params &", "Params " }, { "constant Frame &", "Frame " }, { "thread uint &", "inout uint " }, { "thread ", "" }, { "static ", "" } };
    for (char last = ' '; s < end;) {
        bool word = (last >= 'a' && last <= 'z') || (last >= 'A' && last <= 'Z') || (last >= '0' && last <= '9') || last == '_';
        size_t k = 0, i = 0;
        for (; !word && i < 5; i++) if (!strncmp(s, swap[i][0], strlen(swap[i][0]))) break;
        if (!word && i < 5) { add(to, swap[i][1], strlen(swap[i][1])); s += strlen(swap[i][0]); last = ' '; continue; }
        if (!word && (k = vector_at(s))) {
            int depth = 1;
            bool comma = false;
            const char *e = s + k;
            for (; e < end && depth; e++) { if (*e == '(') depth++; if (*e == ')') depth--; if (*e == ',' && depth == 1) comma = true; }
            if (comma) add(to, s, k); else { add(to, "((", 2); add(to, s, k - 1); add(to, ")(", 2); }
            convert(to, s + k, e - 1);
            add(to, comma ? ")" : "))", comma ? 1 : 2);
            s = e; last = ')';
            continue;
        }
        add(to, s, 1);
        last = *s++;
    }
}

static char *to_hlsl(const char *msl) {
    // The code proper starts at the first forward declaration, after Metal's own helpers.
    const char *from = strstr(msl, "_sf_"), *vs = strstr(msl, "\nvertex "), *fs = strstr(msl, "fragment float4 shader_fs_pm("), *body = fs ? strstr(fs, ") {\n") : NULL;
    if (!from || !vs || !body) return NULL;
    while (from > msl && from[-1] != '\n') from--;
    Text t = { 0 };
    add(&t, kPrelude, sizeof kPrelude - 1);
    convert(&t, from, vs);
    static const char head[] = "\nfloat4 shader_fs_pm(float4 pos : SV_Position) : SV_Target {\n  Frame _f = g_f; Params _p = g_p;\n";
    add(&t, head, sizeof head - 1);
    convert(&t, body + 4, body + strlen(body));
    return t.p;
}

static ID3DBlob *compile(const char *code, const char *entry, const char *kind) {
    ID3DBlob *out = NULL, *err = NULL;
    HRESULT hr = D3DCompile(code, strlen(code), NULL, NULL, NULL, entry, kind, D3DCOMPILE_OPTIMIZATION_LEVEL1, 0, &out, &err);
    if (FAILED(hr)) { snprintf(g_why, sizeof g_why, "%s: %.300s", entry, err ? (const char *)ID3D10Blob_GetBufferPointer(err) : "no compiler"); out = NULL; }
    if (err) ID3D10Blob_Release(err);
    return out;
}

static bool shaders(const char *code, const char *vs, const char *fs, ID3D11VertexShader **v, ID3D11PixelShader **p) {
    ID3DBlob *a = compile(code, vs, "vs_4_0"), *b = a ? compile(code, fs, "ps_4_0") : NULL;
    bool ok = a && b
        && SUCCEEDED(ID3D11Device_CreateVertexShader(g_dev, ID3D10Blob_GetBufferPointer(a), ID3D10Blob_GetBufferSize(a), NULL, v))
        && SUCCEEDED(ID3D11Device_CreatePixelShader(g_dev, ID3D10Blob_GetBufferPointer(b), ID3D10Blob_GetBufferSize(b), NULL, p));
    if (a) ID3D10Blob_Release(a);
    if (b) ID3D10Blob_Release(b);
    return ok;
}

static ID3D11Buffer *buffer(UINT n) { D3D11_BUFFER_DESC d = { .ByteWidth = n, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_CONSTANT_BUFFER }; ID3D11Buffer *b = NULL; ID3D11Device_CreateBuffer(g_dev, &d, NULL, &b); return b; }

static int32_t start_gpu(const char *msl) {
    HRESULT hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0, D3D11_SDK_VERSION, &g_dev, NULL, &g_ctx);
    if (FAILED(hr)) hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0, D3D11_SDK_VERSION, &g_dev, NULL, &g_ctx);
    if (FAILED(hr)) return fail("no graphics driver to draw with", hr);
    char *hlsl = to_hlsl(msl);
    if (!hlsl) return fail("the shader has an unknown shape", 0);
    bool ok = shaders(hlsl, "shader_vs", "shader_fs_pm", &g_cell_vs, &g_cell_ps) && shaders(kMeal, "meal_vs", "meal_fs", &g_meal_vs, &g_meal_ps);
    free(hlsl);
    if (!ok) return -1;
    g_frame_buf = buffer(32); g_param_buf = buffer(64); g_food_buf = buffer(48);
    D3D11_SAMPLER_DESC sd = { .Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR, .AddressU = D3D11_TEXTURE_ADDRESS_CLAMP, .AddressV = D3D11_TEXTURE_ADDRESS_CLAMP, .AddressW = D3D11_TEXTURE_ADDRESS_CLAMP, .MaxLOD = D3D11_FLOAT32_MAX };
    ID3D11Device_CreateSamplerState(g_dev, &sd, &g_sampler);
    D3D11_BLEND_DESC bd = { .RenderTarget[0] = { TRUE, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL } };
    ID3D11Device_CreateBlendState(g_dev, &bd, &g_blend);
    D3D11_RASTERIZER_DESC rd = { .FillMode = D3D11_FILL_SOLID, .CullMode = D3D11_CULL_NONE, .DepthClipEnable = TRUE };
    ID3D11Device_CreateRasterizerState(g_dev, &rd, &g_raster);
    return 0;
}

static bool size_target(int w, int h) {
    static int tw, th;
    if (g_target && w == tw && h == th) return true;
    if (g_view) ID3D11RenderTargetView_Release(g_view);
    if (g_target) ID3D11Texture2D_Release(g_target);
    if (g_back) ID3D11Texture2D_Release(g_back);
    g_view = NULL; g_target = g_back = NULL;
    D3D11_TEXTURE2D_DESC d = { .Width = (UINT)w, .Height = (UINT)h, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_B8G8R8A8_UNORM, .SampleDesc.Count = 1, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_RENDER_TARGET };
    if (FAILED(ID3D11Device_CreateTexture2D(g_dev, &d, NULL, &g_target))) return false;
    ID3D11Device_CreateRenderTargetView(g_dev, (ID3D11Resource *)g_target, NULL, &g_view);
    d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(ID3D11Device_CreateTexture2D(g_dev, &d, NULL, &g_back))) return false;
    if (!g_dc) g_dc = CreateCompatibleDC(NULL);
    BITMAPINFO bi = { .bmiHeader = { .biSize = sizeof(BITMAPINFOHEADER), .biWidth = w, .biHeight = -h, .biPlanes = 1, .biBitCount = 32, .biCompression = BI_RGB } };
    HBITMAP dib = CreateDIBSection(g_dc, &bi, DIB_RGB_COLORS, (void **)&g_bits, NULL, 0);
    if (!dib) return false;
    SelectObject(g_dc, dib);
    if (g_dib) DeleteObject(g_dib);
    g_dib = dib;
    tw = w; th = h;
    return true;
}

// A picture for the cell to hold: 1 the one going in, 2 the result. Straight alpha, not large.
void mg_pixels(int32_t slot, uint32_t w, uint32_t h, const uint8_t *px, size_t n) {
    if (slot < 1 || slot > 2 || !g_dev || !w || !h || n < (size_t)w * h * 4) return;
    uint8_t *q = malloc((size_t)w * h * 4);
    for (size_t i = 0; i < (size_t)w * h; i++) { uint32_t a = px[i * 4 + 3]; for (int k = 0; k < 3; k++) q[i * 4 + k] = (uint8_t)((px[i * 4 + k] * a + 127) / 255); q[i * 4 + 3] = (uint8_t)a; }
    D3D11_TEXTURE2D_DESC d = { .Width = w, .Height = h, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc.Count = 1, .Usage = D3D11_USAGE_IMMUTABLE, .BindFlags = D3D11_BIND_SHADER_RESOURCE };
    D3D11_SUBRESOURCE_DATA data = { q, w * 4, 0 };
    ID3D11Texture2D *t = NULL;
    if (g_pics[slot]) { ID3D11ShaderResourceView_Release(g_pics[slot]); g_pics[slot] = NULL; }
    if (SUCCEEDED(ID3D11Device_CreateTexture2D(g_dev, &d, &data, &t))) { ID3D11Device_CreateShaderResourceView(g_dev, (ID3D11Resource *)t, NULL, &g_pics[slot]); ID3D11Texture2D_Release(t); }
    free(q);
    float big = (float)MAX(w, h);
    g_ratio[slot][0] = (float)w / big; g_ratio[slot][1] = (float)h / big;
}
// Blood sends the pixels a moment later. Until then nothing old may show.
int32_t mg_picture(int32_t slot, const uint8_t *p, size_t n) { (void)p; (void)n; if (slot == 1 && g_pics[1]) { ID3D11ShaderResourceView_Release(g_pics[1]); g_pics[1] = NULL; } return 0; }

static void update(ID3D11Buffer *b, const void *p, size_t n, size_t whole) { uint8_t all[64] = { 0 }; memcpy(all, p, MIN(n, whole)); ID3D11DeviceContext_UpdateSubresource(g_ctx, (ID3D11Resource *)b, 0, NULL, all, 0, 0); }

// `solid` is where the window must catch the mouse although nothing is drawn there.
static void draw(const uint8_t *frame, size_t fn, const uint8_t *params, size_t pn, const float *food, RECT solid) {
    if (!size_target(g_pw, g_ph)) return;
    int slot = (int)food[5];
    ID3D11ShaderResourceView *meal = slot > 0 && slot < 3 ? g_pics[slot] : NULL;
    float none[4] = { 0 };
    D3D11_VIEWPORT vp = { 0, 0, (float)g_pw, (float)g_ph, 0, 1 };
    ID3D11DeviceContext_OMSetRenderTargets(g_ctx, 1, &g_view, NULL);
    ID3D11DeviceContext_ClearRenderTargetView(g_ctx, g_view, none);
    ID3D11DeviceContext_RSSetViewports(g_ctx, 1, &vp);
    ID3D11DeviceContext_RSSetState(g_ctx, g_raster);
    ID3D11DeviceContext_OMSetBlendState(g_ctx, g_blend, none, 0xffffffff);
    if (meal) {
        float f[12] = { (float)g_pw / g_scale, (float)g_ph / g_scale, g_ratio[slot][0], g_ratio[slot][1], food[0], food[1], food[2], food[3], food[4] };
        update(g_food_buf, f, sizeof f, 48);
        ID3D11DeviceContext_IASetPrimitiveTopology(g_ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        ID3D11DeviceContext_VSSetShader(g_ctx, g_meal_vs, NULL, 0);
        ID3D11DeviceContext_PSSetShader(g_ctx, g_meal_ps, NULL, 0);
        ID3D11DeviceContext_VSSetConstantBuffers(g_ctx, 0, 1, &g_food_buf);
        ID3D11DeviceContext_PSSetConstantBuffers(g_ctx, 0, 1, &g_food_buf);
        ID3D11DeviceContext_PSSetShaderResources(g_ctx, 0, 1, &meal);
        ID3D11DeviceContext_PSSetSamplers(g_ctx, 0, 1, &g_sampler);
        ID3D11DeviceContext_Draw(g_ctx, 4, 0);
    }
    update(g_frame_buf, frame, fn, 32);
    update(g_param_buf, params, pn, 64);
    ID3D11Buffer *both[2] = { g_frame_buf, g_param_buf };
    ID3D11DeviceContext_IASetPrimitiveTopology(g_ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetShader(g_ctx, g_cell_vs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(g_ctx, g_cell_ps, NULL, 0);
    ID3D11DeviceContext_PSSetConstantBuffers(g_ctx, 0, 2, both);
    ID3D11DeviceContext_Draw(g_ctx, 3, 0);
    ID3D11DeviceContext_CopyResource(g_ctx, (ID3D11Resource *)g_back, (ID3D11Resource *)g_target);
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ID3D11DeviceContext_Map(g_ctx, (ID3D11Resource *)g_back, 0, D3D11_MAP_READ, 0, &m))) return;
    GdiFlush();
    for (int y = 0; y < g_ph; y++) {
        uint8_t *row = g_bits + (size_t)y * (size_t)g_pw * 4;
        memcpy(row, (uint8_t *)m.pData + (size_t)y * m.RowPitch, (size_t)g_pw * 4);
        if (y >= solid.top && y < solid.bottom) for (int x = solid.left; x < solid.right; x++) if (!row[x * 4 + 3]) row[x * 4 + 3] = 1;
    }
    ID3D11DeviceContext_Unmap(g_ctx, (ID3D11Resource *)g_back, 0);
    lock();
    POINT at = { g_px, g_py };
    unlock();
    POINT zero = { 0 };
    SIZE size = { g_pw, g_ph };
    BLENDFUNCTION b = { AC_SRC_OVER, 0, (BYTE)(fmaxf(0, fminf(1, food[9])) * 255), AC_SRC_ALPHA };
    UpdateLayeredWindow(g_win, NULL, &at, &size, g_dc, &zero, 0, &b, ULW_ALPHA);
    InterlockedIncrement64(&g_frames);
}

// Bit 0: the pointer is on the cell, the result or its buttons. Bit 1: something is being dragged.
// Above that: which button the pointer is on, counting from 1.
int32_t mg_pose(const uint8_t *frame, size_t fn, const uint8_t *params, size_t pn, const float *food, size_t n) {
    static int fresh;
    if (fn < 16 || n < 25 || !g_win) return 0;
    const float *f = (const float *)frame;
    int w = (int)f[0], h = (int)f[1];
    if (w <= 0 || h <= 0) return 0;
    if (w != g_pw || h != g_ph) { g_pw = w; g_ph = h; g_replace = true; }
    if (g_replace) { g_replace = false; settle(); }
    lock();
    g_scale = f[3] > 0 ? f[3] : 1;
    float half = food[2];
    g_result_box = (Box){ food[0] - half * g_ratio[2][0], food[1] - half * g_ratio[2][1], half * g_ratio[2][0] * 2, half * g_ratio[2][1] * 2 };
    g_button_box = (Box){ food[10], food[11], food[12], food[13] };
    g_card_box = (Box){ food[16], food[17], food[18], food[19] };
    g_row_box = (Box){ food[20], food[21], food[22], food[23] };
    bool card = g_result && food[19] > 0, down = g_over || g_moving || (g_dragged && left_down());
    if (!down) g_dragged = false;
    int x = g_px, y = g_py;
    unlock();
    POINT p = { 0 };
    GetCursorPos(&p);
    float mx = (float)(p.x - x) / g_scale, my = (float)(p.y - y) / g_scale;
    bool on = (hypotf(mx - food[6], my - food[7]) < food[8] * 1.1f || (card && in((Box){ food[16], food[17], food[18], food[19] }, mx, my))) && (g_carrying || WindowFromPoint(p) == g_win);
    int32_t row = 0;
    if (on && food[13] > 0 && in(g_button_box, mx, my)) row = 1 + (int32_t)((my - food[11]) / food[13] * food[15]) * (int32_t)food[14] + (int32_t)((mx - food[10]) / food[12] * food[14]);
    // While one is being carried off, the others it passes over do not count.
    lock();
    int32_t place = on && !g_carrying ? place_at(mx, my) : 0;
    unlock();
    RECT solid = { 0 };
    if (down) solid = (RECT){ 0, 0, w, h };
    else if (card) solid = (RECT){ MAX(0, (int)(food[16] * g_scale)), MAX(0, (int)(food[17] * g_scale)), MIN(w, (int)((food[16] + food[18]) * g_scale)), MIN(h, (int)((food[17] + food[19]) * g_scale)) };
    draw(frame, fn, params, pn, food, solid);
    if (!g_shown) { g_shown = true; fresh = 12; ShowWindowAsync(g_win, SW_SHOWNOACTIVATE); }
    // Blood shows its window about now too, and the cell belongs in front of it.
    if (fresh > 0) { fresh--; SetWindowPos(g_win, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS); }
    if (g_labels) {
        RECT r;
        if (GetWindowRect(g_labels, &r) && (r.left != x || r.top != y)) SetWindowPos(g_labels, g_win, x, y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
        blood_win_set_window_opacity(g_labels, fmaxf(0, fminf(1, food[9])));
    }
    return (on ? 1 : 0) | (down ? 2 : 0) | row << 2 | place << 16;
}

// Windows only lets the program in use come to the front, and a copy started by an update is not that one.
// Being on top of everything for a moment is allowed, and leaves the window above the others.
void mg_front(uint64_t host) {
    HWND w = blood_win_hwnd_for_host(host);
    if (!w) return;
    SetWindowPos(w, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetWindowPos(w, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetForegroundWindow(w);
}
void mg_hide(void) { if (g_shown) { g_shown = false; ShowWindowAsync(g_win, SW_HIDE); } }
void mg_result(const uint8_t *p, size_t n) { wchar_t *w = n ? wide_path(p, n) : NULL; lock(); free(g_result); g_result = w; unlock(); }
static wchar_t *held_now(void) { lock(); wchar_t *w = g_held ? _wcsdup(g_held) : NULL; unlock(); return w; }
void mg_row(const uint8_t *p, size_t n) {
    lock();
    while (g_row_n) free(g_row[--g_row_n]);
    for (size_t at = 0; n && at <= n && g_row_n < ROW;) {
        size_t end = at;
        while (end < n && p[end]) end++;
        g_row[g_row_n++] = wide_path(p + at, end - at);
        at = end + 1;
    }
    unlock();
}

// ---- Files dragged in ----

static bool has_files(IDataObject *d) { FORMATETC f = { CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL }; return !g_carrying && IDataObject_QueryGetData(d, &f) == S_OK; }
static bool g_takes;
static void say_at(const char *what, POINTL p, const wchar_t *path) {
    lock();
    int x = MAX(0, (int)((float)(p.x - g_px) / g_scale)), y = MAX(0, (int)((float)(p.y - g_py) / g_scale));
    unlock();
    char head[64];
    snprintf(head, sizeof head, path ? "%s %d %d " : "%s %d %d", what, x, y);
    post_own(path ? narrow(path, head) : _strdup(head));
}
static void set_over(bool on) { lock(); g_over = on; if (!on) g_dragged = false; unlock(); }
static HRESULT STDMETHODCALLTYPE in_query(IDropTarget *t, REFIID id, void **out) { if (IsEqualIID(id, &IID_IUnknown) || IsEqualIID(id, &IID_IDropTarget)) { *out = t; return S_OK; } *out = NULL; return E_NOINTERFACE; }
static ULONG STDMETHODCALLTYPE in_ref(IDropTarget *t) { (void)t; return 1; }
static HRESULT STDMETHODCALLTYPE in_over(IDropTarget *t, DWORD k, POINTL p, DWORD *effect) {
    (void)t; (void)k;
    static POINTL had;
    *effect = g_takes ? *effect & DROPEFFECT_COPY : DROPEFFECT_NONE;
    if (g_takes && (p.x != had.x || p.y != had.y)) { had = p; say_at("over", p, NULL); }
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE in_enter(IDropTarget *t, IDataObject *d, DWORD k, POINTL p, DWORD *effect) { g_takes = has_files(d); if (g_takes) set_over(true); return in_over(t, k, p, effect); }
static HRESULT STDMETHODCALLTYPE in_leave(IDropTarget *t) { (void)t; if (g_takes) { set_over(false); post("out"); } return S_OK; }
// Says "drop X Y FILE" for each of the files, or the word given and the file. Gives how many there are.
static UINT files_from(IDataObject *d, const char *word, POINTL p) {
    FORMATETC f = { CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    STGMEDIUM m = { 0 };
    UINT n = 0;
    if (SUCCEEDED(IDataObject_GetData(d, &f, &m))) {
        HDROP h = m.hGlobal;
        n = DragQueryFileW(h, 0xffffffff, NULL, 0);
        for (UINT i = 0; i < n; i++) {
            UINT len = DragQueryFileW(h, i, NULL, 0) + 1;
            wchar_t *w = calloc(len, sizeof *w);
            DragQueryFileW(h, i, w, len);
            if (word) post_own(narrow(w, word)); else say_at("drop", p, w);
            free(w);
        }
        ReleaseStgMedium(&m);
    }
    return n;
}
static HRESULT STDMETHODCALLTYPE in_drop(IDropTarget *t, IDataObject *d, DWORD k, POINTL p, DWORD *effect) {
    (void)t; (void)k;
    UINT n = g_takes ? files_from(d, NULL, p) : 0;
    if (n) post("all");
    // Never "moved": the program the file came from would then delete it.
    *effect = n ? DROPEFFECT_COPY : DROPEFFECT_NONE;
    set_over(false);
    if (!n) post("out");
    return S_OK;
}
static IDropTargetVtbl g_in_table = { in_query, in_ref, in_ref, in_enter, in_over, in_leave, in_drop };
static IDropTarget g_in = { &g_in_table };

// ---- "Shrink with macrophage" in Explorer's menu ----

// Explorer hands all the chosen files to this program at once, as if they were dropped on it. Windows starts
// it first when it is not running.
static HRESULT STDMETHODCALLTYPE ask_enter(IDropTarget *t, IDataObject *d, DWORD k, POINTL p, DWORD *effect) { (void)t; (void)d; (void)k; (void)p; *effect = DROPEFFECT_COPY; return S_OK; }
static HRESULT STDMETHODCALLTYPE ask_over(IDropTarget *t, DWORD k, POINTL p, DWORD *effect) { (void)t; (void)k; (void)p; *effect = DROPEFFECT_COPY; return S_OK; }
static HRESULT STDMETHODCALLTYPE ask_leave(IDropTarget *t) { (void)t; return S_OK; }
static HRESULT STDMETHODCALLTYPE ask_drop(IDropTarget *t, IDataObject *d, DWORD k, POINTL p, DWORD *effect) {
    (void)t; (void)k; (void)p;
    *effect = files_from(d, "feed ", p) ? DROPEFFECT_COPY : DROPEFFECT_NONE;
    if (*effect) post("fed");
    return S_OK;
}
static IDropTargetVtbl g_ask_table = { in_query, in_ref, in_ref, ask_enter, ask_over, ask_leave, ask_drop };
static IDropTarget g_ask = { &g_ask_table };
static HRESULT STDMETHODCALLTYPE make_query(IClassFactory *f, REFIID id, void **out) { if (IsEqualIID(id, &IID_IUnknown) || IsEqualIID(id, &IID_IClassFactory)) { *out = f; return S_OK; } *out = NULL; return E_NOINTERFACE; }
static ULONG STDMETHODCALLTYPE make_ref(IClassFactory *f) { (void)f; return 1; }
static HRESULT STDMETHODCALLTYPE make_one(IClassFactory *f, IUnknown *outer, REFIID id, void **out) { (void)f; *out = NULL; return outer ? CLASS_E_NOAGGREGATION : in_query(&g_ask, id, out); }
static HRESULT STDMETHODCALLTYPE make_lock(IClassFactory *f, BOOL on) { (void)f; (void)on; return S_OK; }
static IClassFactoryVtbl g_make_table = { make_query, make_ref, make_ref, make_one, make_lock };
static IClassFactory g_make = { &g_make_table };
static const GUID kAsk = { 0x6c1f9a52, 0x3b0e, 0x4d5c, { 0x9e, 0x47, 0x1d, 0x52, 0xb8, 0x0a, 0x7e, 0x33 } };
#define ASK L"{6C1F9A52-3B0E-4D5C-9E47-1D52B80A7E33}"

static bool write_key(const wchar_t *key, const wchar_t *name, const wchar_t *value) {
    wchar_t had[4200];
    DWORD n = sizeof had;
    if (!RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_SZ, NULL, had, &n) && !wcscmp(had, value)) return false;
    return !RegSetKeyValueW(HKEY_CURRENT_USER, key, name, REG_SZ, value, (DWORD)((wcslen(value) + 1) * sizeof(wchar_t)));
}

// Written for this person only, so it needs no administrator. Every start writes it again, because the folder
// with the program may have been moved.
int32_t mg_offer(int32_t on) {
    static const wchar_t *const kinds[] = { L"png", L"jpg", L"jpeg", L"webp", L"gif", L"bmp", L"tif", L"tiff", L"tga", L"qoi", L"heic", L"heif" };
    const wchar_t *const program = L"Software\\Classes\\CLSID\\" ASK;
    wchar_t exe[4096] = { 0 }, line[4200], key[200], build[16] = L"";
    bool news = false;
    GetModuleFileNameW(NULL, exe, 4000);
    _snwprintf(line, 4200, L"\"%ls\"", exe);
    if (on) {
        news |= write_key(program, NULL, L"macrophage");
        news |= write_key(L"Software\\Classes\\CLSID\\" ASK L"\\LocalServer32", NULL, line);
    } else news |= !RegDeleteTreeW(HKEY_CURRENT_USER, program);
    _snwprintf(line, 4200, L"\"%ls\",0", exe);
    for (size_t i = 0; i < sizeof kinds / sizeof *kinds; i++) {
        _snwprintf(key, 200, L"Software\\Classes\\SystemFileAssociations\\.%ls\\shell\\macrophage", kinds[i]);
        if (!on) { news |= !RegDeleteTreeW(HKEY_CURRENT_USER, key); continue; }
        news |= write_key(key, NULL, L"Shrink with macrophage");
        news |= write_key(key, L"Icon", line);
        news |= write_key(key, L"MultiSelectModel", L"Player");
        wcscat(key, L"\\DropTarget");
        news |= write_key(key, L"Clsid", ASK);
    }
    if (news) SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
    if (!on) return 0;
    // Windows 11 keeps lines like this one behind "Show more options".
    DWORD n = sizeof build;
    RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"CurrentBuildNumber", RRF_RT_REG_SZ, NULL, build, &n);
    return _wtoi(build) >= 22000 ? 2 : 1;
}
// Files never come on the command line here.
int32_t mg_hand(const uint8_t *p, size_t n) { (void)p; (void)n; return 0; }

// ---- The finished picture dragged out ----

static void carry_out(void) {
    wchar_t *path = held_now();
    PIDLIST_ABSOLUTE id = NULL;
    if (!path || GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES || FAILED(SHParseDisplayName(path, NULL, &id, 0, NULL))) { free(path); post("gone"); return; }
    char *taken = narrow(path, "taken ");
    free(path);
    IShellFolder *in_folder = NULL;
    PCUITEMID_CHILD child = NULL;
    IDataObject *data = NULL;
    DWORD effect = 0;
    if (SUCCEEDED(SHBindToParent(id, &IID_IShellFolder, (void **)&in_folder, &child))) {
        IShellFolder_GetUIObjectOf(in_folder, g_win, 1, &child, &IID_IDataObject, NULL, (void **)&data);
        IShellFolder_Release(in_folder);
    }
    if (data) {
        g_carrying = true;
        // Comes back when the button is let go. Messages for this window still get through meanwhile.
        HRESULT hr = SHDoDragDrop(g_win, data, NULL, DROPEFFECT_COPY, &effect);
        g_carrying = false;
        IDataObject_Release(data);
        post(hr == DRAGDROP_S_DROP && effect != DROPEFFECT_NONE ? taken : "back");
    }
    free(taken);
    CoTaskMemFree(id);
}

// ---- The clipboard ----

// The whole finished picture: few programs can paste a WebP.
static uint8_t *g_stock;
static uint32_t g_stock_w, g_stock_h;
void mg_stock(uint32_t w, uint32_t h, const uint8_t *px, size_t n, const uint8_t *png, size_t m) {
    (void)png; (void)m;
    if (n < (size_t)w * h * 4) return;
    // Nothing: until the next picture is ready there is none to hand out.
    uint8_t *q = n ? malloc(n) : NULL;
    if (q) memcpy(q, px, n);
    lock();
    free(g_stock);
    g_stock = q; g_stock_w = w; g_stock_h = h;
    unlock();
}

static HGLOBAL picture_block(void) {
    lock();
    size_t w = g_stock_w, h = g_stock_h;
    HGLOBAL g = g_stock ? GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + w * h * 4) : NULL;
    if (g) {
        BITMAPINFOHEADER *b = GlobalLock(g);
        *b = (BITMAPINFOHEADER){ .biSize = sizeof *b, .biWidth = (LONG)w, .biHeight = (LONG)h, .biPlanes = 1, .biBitCount = 32, .biCompression = BI_RGB, .biSizeImage = (DWORD)(w * h * 4) };
        uint8_t *to = (uint8_t *)(b + 1);
        // Rows go from the bottom up, and see-through parts become white.
        for (size_t y = 0; y < h; y++) for (size_t x = 0; x < w; x++) {
            const uint8_t *s = g_stock + ((h - 1 - y) * w + x) * 4;
            uint8_t *d = to + (y * w + x) * 4;
            for (int k = 0; k < 3; k++) d[k] = (uint8_t)((s[2 - k] * s[3] + 255 * (255 - s[3]) + 127) / 255);
            d[3] = 0;
        }
        GlobalUnlock(g);
    }
    unlock();
    return g;
}

// `path` is one file, or several with line breaks between them. Several go as files alone: that is what
// mail and messages paste them from.
static LRESULT copy_file(const wchar_t *path) {
    bool several = wcschr(path, L'\n') != NULL;
    if (!several && GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) return -1;
    // Another program may be looking at the clipboard just now.
    int tries = 0;
    while (!OpenClipboard(g_win)) { if (++tries == 20) return -1; Sleep(10); }
    EmptyClipboard();
    size_t n = (wcslen(path) + 2) * sizeof(wchar_t);
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DROPFILES) + n);
    if (g) {
        DROPFILES *d = GlobalLock(g);
        d->pFiles = sizeof *d;
        d->fWide = TRUE;
        memcpy(d + 1, path, n - sizeof(wchar_t));
        for (wchar_t *c = (wchar_t *)(d + 1); *c; c++) if (*c == L'\n') *c = 0;
        GlobalUnlock(g);
        if (!SetClipboardData(CF_HDROP, g)) GlobalFree(g);
    }
    HGLOBAL b = several ? NULL : picture_block();
    if (b && !SetClipboardData(CF_DIB, b)) GlobalFree(b);
    CloseClipboard();
    return 0;
}

// What is on the clipboard goes, if it came from here.
static void uncopy(void) {
    int tries = 0;
    if (GetClipboardOwner() != g_win) return;
    while (!OpenClipboard(g_win)) { if (++tries == 20) return; Sleep(10); }
    if (GetClipboardOwner() == g_win) EmptyClipboard();
    CloseClipboard();
}

// ---- Screenshots that are only copied ----

// Windows saves few screenshots: Print Screen and Alt+Print Screen only copy, and so does Windows+Shift+S
// on Windows 10. Such a picture is written to a file of our own and handed to the cell. Other copied
// pictures are left alone, and nothing is read before it is clear that it is a screenshot.
static volatile bool g_catch;
static bool g_snip_front;                // the snipping screen, or the Snipping Tool, is in front
static ULONGLONG g_snip_left;
// The latest catches. Windows or another program may save the same picture a moment later.
typedef struct { uint64_t when, look; bool file; } Caught;   // `file`: the saved one was taken instead
static Caught g_caught[8];
static uint32_t g_caught_n;
static wchar_t *g_wait;                  // caught, but it may still turn up as a file
enum { WAIT_FOR_FILE = 8, WAIT_MS = 1500 };

static uint64_t ticks(FILETIME t) { return (uint64_t)t.dwHighDateTime << 32 | t.dwLowDateTime; }
static uint64_t now_ticks(void) { FILETIME t; GetSystemTimeAsFileTime(&t); return ticks(t); }

static bool program_is(HWND w, const wchar_t *const *names) {
    DWORD pid = 0, n = MAX_PATH;
    wchar_t path[MAX_PATH] = { 0 };
    if (w) GetWindowThreadProcessId(w, &pid);
    HANDLE h = pid ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid) : NULL;
    if (!h) return false;
    BOOL ok = QueryFullProcessImageNameW(h, 0, path, &n);
    CloseHandle(h);
    const wchar_t *cut = ok ? wcsrchr(path, L'\\') : NULL;
    for (; cut && *names; names++) if (!_wcsicmp(cut + 1, *names)) return true;
    return false;
}
static const wchar_t *const kSnippers[] = { L"ScreenClippingHost.exe", L"SnippingTool.exe", L"ScreenSketch.exe", NULL };
// Windows' own clipboard service holds what the snipping screen copies.
static const wchar_t *const kSnipOwners[] = { L"svchost.exe", L"ScreenClippingHost.exe", L"SnippingTool.exe", L"ScreenSketch.exe", NULL };

static void CALLBACK fronted(HWINEVENTHOOK h, DWORD e, HWND w, LONG o, LONG c, DWORD t, DWORD ms) {
    (void)h; (void)e; (void)o; (void)c; (void)t; (void)ms;
    if (!g_catch) return;
    bool snip = program_is(w, kSnippers);
    if (!snip && g_snip_front) g_snip_left = GetTickCount64();
    g_snip_front = snip;
}

// Print Screen gives the whole desktop, Alt+Print Screen the window in front, less its unseen edges.
static bool screen_sized(HBITMAP b) {
    BITMAP m;
    RECT r;
    if (!GetObjectW(b, sizeof m, &m)) return false;
    if (m.bmWidth == GetSystemMetrics(SM_CXVIRTUALSCREEN) && m.bmHeight == GetSystemMetrics(SM_CYVIRTUALSCREEN)) return true;
    if (!GetWindowRect(GetForegroundWindow(), &r)) return false;
    long w = r.right - r.left - m.bmWidth, h = r.bottom - r.top - m.bmHeight;
    return w >= 0 && w <= 48 && h >= 0 && h <= 48;
}

// What a picture looks like, without what is see-through, so that two files of it can be told to be the same.
static uint64_t look_of(IWICImagingFactory *f, IWICBitmapSource *from) {
    IWICBitmapSource *plain = NULL;
    UINT w = 0, h = 0;
    uint64_t sum = 0;
    (void)f;
    if (FAILED(WICConvertBitmapSource(&GUID_WICPixelFormat24bppBGR, from, &plain))) return 0;
    if (SUCCEEDED(IWICBitmapSource_GetSize(plain, &w, &h)) && w && h && w < 65536) {
        UINT row = w * 3;
        uint8_t *line = malloc(row);
        sum = 1469598103934665603ull ^ ((uint64_t)w << 32 | h);
        for (UINT y = 0; y < h; y++) {
            WICRect at = { 0, (INT)y, (INT)w, 1 };
            if (FAILED(IWICBitmapSource_CopyPixels(plain, &at, row, row, line))) { sum = 0; break; }
            for (UINT i = 0; i < row; i++) sum = (sum ^ line[i]) * 1099511628211ull;
        }
        free(line);
    }
    IWICBitmapSource_Release(plain);
    return sum;
}

static IWICImagingFactory *pictures(void) {
    IWICImagingFactory *f = NULL;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);   // does nothing on a thread that has done this already
    return SUCCEEDED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&f)) ? f : NULL;
}

static uint64_t look_of_file(const wchar_t *path) {
    IWICImagingFactory *f = pictures();
    IWICBitmapDecoder *d = NULL;
    IWICBitmapFrameDecode *one = NULL;
    uint64_t sum = 0;
    if (f && SUCCEEDED(IWICImagingFactory_CreateDecoderFromFilename(f, path, NULL, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &d)) && SUCCEEDED(IWICBitmapDecoder_GetFrame(d, 0, &one))) sum = look_of(f, (IWICBitmapSource *)one);
    if (one) IWICBitmapFrameDecode_Release(one);
    if (d) IWICBitmapDecoder_Release(d);
    if (f) IWICImagingFactory_Release(f);
    return sum;
}

static bool write_png(IWICImagingFactory *f, IWICBitmapSource *from, const wchar_t *path) {
    IWICStream *s = NULL;
    IWICBitmapEncoder *e = NULL;
    IWICBitmapFrameEncode *one = NULL;
    bool ok = SUCCEEDED(IWICImagingFactory_CreateStream(f, &s)) && SUCCEEDED(IWICStream_InitializeFromFilename(s, path, GENERIC_WRITE))
        && SUCCEEDED(IWICImagingFactory_CreateEncoder(f, &GUID_ContainerFormatPng, NULL, &e)) && SUCCEEDED(IWICBitmapEncoder_Initialize(e, (IStream *)s, WICBitmapEncoderNoCache))
        && SUCCEEDED(IWICBitmapEncoder_CreateNewFrame(e, &one, NULL)) && SUCCEEDED(IWICBitmapFrameEncode_Initialize(one, NULL))
        && SUCCEEDED(IWICBitmapFrameEncode_WriteSource(one, from, NULL)) && SUCCEEDED(IWICBitmapFrameEncode_Commit(one)) && SUCCEEDED(IWICBitmapEncoder_Commit(e));
    if (one) IWICBitmapFrameEncode_Release(one);
    if (e) IWICBitmapEncoder_Release(e);
    if (s) IWICStream_Release(s);
    if (!ok) DeleteFileW(path);
    return ok;
}

// Our own copies are kept for a day, so that undo and another recipe still work on them.
static bool own_folder(wchar_t *dir) {
    DWORD n = GetTempPathW(MAX_PATH - 80, dir);
    if (!n || n > MAX_PATH - 80) return false;
    wcscat(dir, L"macrophage");
    return CreateDirectoryW(dir, NULL) || GetLastError() == ERROR_ALREADY_EXISTS;
}
static void clear_old(void) {
    wchar_t dir[MAX_PATH], one[MAX_PATH * 2];
    WIN32_FIND_DATAW d;
    if (!own_folder(dir)) return;
    _snwprintf(one, MAX_PATH * 2, L"%ls\\Screenshot *.png", dir);
    HANDLE h = FindFirstFileW(one, &d);
    if (h == INVALID_HANDLE_VALUE) return;
    do if (now_ticks() - ticks(d.ftLastWriteTime) > 24ull * 3600 * 10000000) { _snwprintf(one, MAX_PATH * 2, L"%ls\\%ls", dir, d.cFileName); DeleteFileW(one); } while (FindNextFileW(h, &d));
    FindClose(h);
}

static void hand_on(void) {
    KillTimer(g_win, WAIT_FOR_FILE);
    lock();
    wchar_t *w = g_wait;
    g_wait = NULL;
    unlock();
    if (w) post_own(narrow(w, "shot "));
    free(w);
}

static void copied(void) {
    // Down now, or pressed since the last time something was copied.
    bool pressed = GetAsyncKeyState(VK_SNAPSHOT) != 0;
    HWND owner = GetClipboardOwner();
    if (!g_catch || !IsClipboardFormatAvailable(CF_BITMAP)) return;
    // Windows+Print Screen belongs to the desktop's window and is always saved, so its file is enough.
    bool key = !owner && CountClipboardFormats() <= 3;
    bool snip = owner && (g_snip_front || GetTickCount64() - g_snip_left < 3000) && program_is(owner, kSnipOwners);
    if (!key && !snip) return;
    int tries = 0;
    while (!OpenClipboard(g_win)) { if (++tries == 20) return; Sleep(10); }
    IWICImagingFactory *f = pictures();
    IWICBitmap *got = NULL;
    HBITMAP b = NULL;
    // The keys leave a bitmap and nothing else. A program that has quit leaves more, or other things.
    if (key) key = EnumClipboardFormats(0) == CF_BITMAP && !GetClipboardOwner();
    if (f && (key || snip)) b = GetClipboardData(CF_BITMAP);
    if (b && (snip || pressed || screen_sized(b))) IWICImagingFactory_CreateBitmapFromHBITMAP(f, b, NULL, WICBitmapIgnoreAlpha, &got);
    CloseClipboard();
    if (got) {
        wchar_t dir[MAX_PATH], path[MAX_PATH * 2];
        SYSTEMTIME t;
        GetLocalTime(&t);
        clear_old();
        if (own_folder(dir)) {
            _snwprintf(path, MAX_PATH * 2, L"%ls\\Screenshot %04d-%02d-%02d %02d%02d%02d.png", dir, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
            // Two in one second would get the same name.
            if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) _snwprintf(wcsrchr(path, L'.'), 10, L" %03d.png", t.wMilliseconds);
            Caught c = { now_ticks(), look_of(f, (IWICBitmapSource *)got), false };
            // A key held down copies the same screen again and again. The Snipping Tool copies each picture
            // twice, and once more when asked to.
            bool again = false;
            lock();
            for (int i = 0; i < 8; i++) if (c.look && c.look == g_caught[i].look && c.when - g_caught[i].when < (snip ? 6000000000ull : 20000000ull)) again = true;
            unlock();
            if (!again && write_png(f, (IWICBitmapSource *)got, path)) {
                hand_on();
                lock();
                g_caught[g_caught_n++ % 8] = c;
                g_wait = _wcsdup(path);
                unlock();
                SetTimer(g_win, WAIT_FOR_FILE, WAIT_MS, NULL);
            }
        }
        IWICBitmap_Release(got);
    }
    if (f) IWICImagingFactory_Release(f);
}

// A screenshot has turned up as a file. While its copy still waits, the file takes its place. Once the
// copy was handed on, the file is the same picture again. `made` is when the file was made.
static bool had_already(const wchar_t *path, uint64_t made) {
    Caught near_by[8];
    int n = 0;
    lock();
    bool waiting = g_wait != NULL;
    for (int i = 0; i < 8; i++) if (g_caught[i].when && g_caught[i].look && !g_caught[i].file && made + 50000000ull > g_caught[i].when && made < g_caught[i].when + 150000000ull) near_by[n++] = g_caught[i];
    if (waiting) { free(g_wait); g_wait = NULL; g_caught[(g_caught_n - 1) % 8].file = true; }
    unlock();
    if (waiting || !n) return false;
    uint64_t look = look_of_file(path);
    for (int i = 0; i < n; i++) if (look && near_by[i].look == look) return true;
    return false;
}

// ---- The Recycle Bin ----

// Where each file went that this app put there, so that undo can bring it back.
typedef struct Gone { struct Gone *next; wchar_t *from, *to; } Gone;
static Gone *g_gone;
static wchar_t *g_went;

static HRESULT STDMETHODCALLTYPE sink_query(IFileOperationProgressSink *t, REFIID id, void **out) { if (IsEqualIID(id, &IID_IUnknown) || IsEqualIID(id, &IID_IFileOperationProgressSink)) { *out = t; return S_OK; } *out = NULL; return E_NOINTERFACE; }
static ULONG STDMETHODCALLTYPE sink_ref(IFileOperationProgressSink *t) { (void)t; return 1; }
static HRESULT STDMETHODCALLTYPE sink_0(IFileOperationProgressSink *t) { (void)t; return S_OK; }
static HRESULT STDMETHODCALLTYPE sink_finish(IFileOperationProgressSink *t, HRESULT h) { (void)t; (void)h; return S_OK; }
static HRESULT STDMETHODCALLTYPE sink_pre_rename(IFileOperationProgressSink *t, DWORD f, IShellItem *i, LPCWSTR n) { (void)t; (void)f; (void)i; (void)n; return S_OK; }
static HRESULT STDMETHODCALLTYPE sink_post_rename(IFileOperationProgressSink *t, DWORD f, IShellItem *i, LPCWSTR n, HRESULT h, IShellItem *o) { (void)t; (void)f; (void)i; (void)n; (void)h; (void)o; return S_OK; }
static HRESULT STDMETHODCALLTYPE sink_pre_move(IFileOperationProgressSink *t, DWORD f, IShellItem *i, IShellItem *d, LPCWSTR n) { (void)t; (void)f; (void)i; (void)d; (void)n; return S_OK; }
static HRESULT STDMETHODCALLTYPE sink_post_move(IFileOperationProgressSink *t, DWORD f, IShellItem *i, IShellItem *d, LPCWSTR n, HRESULT h, IShellItem *o) { (void)t; (void)f; (void)i; (void)d; (void)n; (void)h; (void)o; return S_OK; }
// Without the Recycle Bin (a network folder, say) this would delete for good: refuse that.
static HRESULT STDMETHODCALLTYPE sink_pre_delete(IFileOperationProgressSink *t, DWORD f, IShellItem *i) { (void)t; (void)i; return f & TSF_DELETE_RECYCLE_IF_POSSIBLE ? S_OK : E_ABORT; }
static HRESULT STDMETHODCALLTYPE sink_post_delete(IFileOperationProgressSink *t, DWORD f, IShellItem *i, HRESULT h, IShellItem *made) {
    (void)t; (void)f; (void)i;
    LPWSTR p = NULL;
    if (SUCCEEDED(h) && made && SUCCEEDED(IShellItem_GetDisplayName(made, SIGDN_FILESYSPATH, &p))) { free(g_went); g_went = _wcsdup(p); CoTaskMemFree(p); }
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE sink_pre_new(IFileOperationProgressSink *t, DWORD f, IShellItem *d, LPCWSTR n) { (void)t; (void)f; (void)d; (void)n; return S_OK; }
static HRESULT STDMETHODCALLTYPE sink_post_new(IFileOperationProgressSink *t, DWORD f, IShellItem *d, LPCWSTR n, LPCWSTR m, DWORD a, HRESULT h, IShellItem *o) { (void)t; (void)f; (void)d; (void)n; (void)m; (void)a; (void)h; (void)o; return S_OK; }
static HRESULT STDMETHODCALLTYPE sink_progress(IFileOperationProgressSink *t, UINT a, UINT b) { (void)t; (void)a; (void)b; return S_OK; }
static IFileOperationProgressSinkVtbl g_sink_table = { sink_query, sink_ref, sink_ref, sink_0, sink_finish, sink_pre_rename, sink_post_rename, sink_pre_move, sink_post_move, sink_pre_move, sink_post_move, sink_pre_delete, sink_post_delete, sink_pre_new, sink_post_new, sink_progress, sink_0, sink_0, sink_0 };
static IFileOperationProgressSink g_sink = { &g_sink_table };

static LRESULT to_bin(const wchar_t *path) {
    IFileOperation *op = NULL;
    IShellItem *it = NULL;
    free(g_went);
    g_went = NULL;
    if (FAILED(CoCreateInstance(&CLSID_FileOperation, NULL, CLSCTX_ALL, &IID_IFileOperation, (void **)&op))) return -1;
    BOOL stopped = TRUE;
    IFileOperation_SetOperationFlags(op, FOF_ALLOWUNDO | FOF_NO_UI | FOFX_RECYCLEONDELETE);
    HRESULT hr = SHCreateItemFromParsingName(path, NULL, &IID_IShellItem, (void **)&it);
    if (SUCCEEDED(hr)) hr = IFileOperation_DeleteItem(op, it, &g_sink);
    if (SUCCEEDED(hr)) hr = IFileOperation_PerformOperations(op);
    if (SUCCEEDED(hr)) IFileOperation_GetAnyOperationsAborted(op, &stopped);
    if (it) IShellItem_Release(it);
    IFileOperation_Release(op);
    if (FAILED(hr) || stopped || GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) return -1;
    if (g_went) { Gone *g = malloc(sizeof *g); *g = (Gone){ g_gone, _wcsdup(path), g_went }; g_gone = g; g_went = NULL; }
    return 0;
}

static LRESULT from_bin(const wchar_t *path) {
    for (Gone **g = &g_gone; *g; g = &(*g)->next) {
        Gone *it = *g;
        if (_wcsicmp(it->from, path)) continue;
        // Never overwrites: it fails if there is a new file under the old name.
        if (!MoveFileExW(it->to, path, 0)) return -1;
        // The bin keeps "$Rxyz.png" and a note about it, "$Ixyz.png".
        wchar_t *name = wcsrchr(it->to, L'\\');
        if (name && name[1] == L'$' && name[2] == L'R') { name[2] = L'I'; DeleteFileW(it->to); }
        *g = it->next;
        free(it->from); free(it->to); free(it);
        return 0;
    }
    return GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES ? -1 : 0;
}

// ---- The icon by the clock ----

static wchar_t *g_menu;
static UINT g_bar_made;

static bool light_bar(void) { DWORD v = 0, n = sizeof v; RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"SystemUsesLightTheme", RRF_RT_REG_DWORD, NULL, &v, &n); return v != 0; }

// The same outline as in the Mac's menu bar.
static HICON make_icon(void) {
    int n = MAX(16, GetSystemMetrics(SM_CXSMICON));
    BITMAPV5HEADER h = { .bV5Size = sizeof h, .bV5Width = n, .bV5Height = -n, .bV5Planes = 1, .bV5BitCount = 32, .bV5Compression = BI_BITFIELDS, .bV5RedMask = 0xff0000, .bV5GreenMask = 0xff00, .bV5BlueMask = 0xff, .bV5AlphaMask = 0xff000000 };
    uint32_t *px = NULL, ink = light_bar() ? 0x1a1a1a : 0xf2f2f2;
    HBITMAP c = CreateDIBSection(NULL, (BITMAPINFO *)&h, DIB_RGB_COLORS, (void **)&px, NULL, 0), m = CreateBitmap(n, n, 1, 1, NULL);
    for (int y = 0; px && y < n; y++) for (int x = 0; x < n; x++) {
        uint32_t hit = 0;
        for (int k = 0; k < 16; k++) {
            double qx = (x + (k % 4 + 0.5) / 4) * 17 / n + 0.5, qy = 17.5 - (y + (k / 4 + 0.5) / 4) * 17 / n, a = atan2(qy - 9, qx - 9);
            bool body = hypot(qx - 9, qy - 9) < 6.9 + 0.9 * sin(a * 5) + 0.5 * sin(a * 3 + 1);
            bool hole = hypot((qx - 8.4) / 2.8, (qy - 8.9) / 2.3) < 1 || hypot(qx - 12.3, qy - 11.9) < 0.9;
            hit += body && !hole;
        }
        px[y * n + x] = hit * 255 / 16 << 24 | ink;
    }
    ICONINFO i = { .fIcon = TRUE, .hbmMask = m, .hbmColor = c };
    HICON icon = CreateIconIndirect(&i);
    DeleteObject(c); DeleteObject(m);
    return icon;
}

static void show_icon(DWORD how) {
    static HICON had;
    NOTIFYICONDATAW d = { .cbSize = sizeof d, .hWnd = g_win, .uID = 1, .uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP, .uCallbackMessage = TELL_TRAY, .szTip = L"macrophage" };
    HICON icon = how == NIM_DELETE ? NULL : make_icon();
    d.hIcon = icon;
    Shell_NotifyIconW(how, &d);
    if (had) DestroyIcon(had);
    had = icon;
}

// Lines of "id, tab, 1 if ticked, tab, words". A dash is a dividing line, no id means words only.
static void show_menu(void) {
    lock();
    wchar_t *all = g_menu ? _wcsdup(g_menu) : NULL, *ids[64] = { 0 };
    unlock();
    if (!all) return;
    HMENU m = CreatePopupMenu();
    UINT n = 0;
    for (wchar_t *l = all, *next; l && n < 63; l = next) {
        next = wcschr(l, L'\n');
        if (next) *next++ = 0;
        wchar_t *a = wcschr(l, L'\t'), *b = a ? wcschr(a + 1, L'\t') : NULL;
        if (!b) { AppendMenuW(m, MF_SEPARATOR, 0, NULL); continue; }
        *a = *b = 0;
        ids[++n] = l;
        wchar_t label[300];
        _snwprintf(label, 300, L"%ls%ls", b + 1, wcscmp(l, L"options") ? L"" : L"\tCtrl+Alt+M");
        label[299] = 0;
        AppendMenuW(m, MF_STRING | (a[1] == L'1' ? MF_CHECKED : 0) | (*l ? 0 : MF_GRAYED), n, label);
    }
    POINT p;
    GetCursorPos(&p);
    // Without this the menu does not close on a click elsewhere.
    SetForegroundWindow(g_win);
    UINT k = (UINT)TrackPopupMenuEx(m, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, p.x, p.y, g_win, NULL);
    PostMessageW(g_win, WM_NULL, 0, 0);
    if (k && k < 64 && ids[k]) post_own(narrow(ids[k], "menu "));
    DestroyMenu(m);
    free(all);
}
void mg_menu(const uint8_t *p, size_t n) { wchar_t *w = wide(p, n); lock(); free(g_menu); g_menu = w; unlock(); }

static void choose_folder(void) {
    IFileOpenDialog *d = NULL;
    IShellItem *it = NULL;
    LPWSTR p = NULL;
    DWORD o = 0;
    if (FAILED(CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_ALL, &IID_IFileOpenDialog, (void **)&d))) return;
    IFileOpenDialog_GetOptions(d, &o);
    IFileOpenDialog_SetOptions(d, o | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    IFileOpenDialog_SetOkButtonLabel(d, L"Save results here");
    SetForegroundWindow(g_win);
    if (SUCCEEDED(IFileOpenDialog_Show(d, NULL)) && SUCCEEDED(IFileOpenDialog_GetResult(d, &it))) {
        if (SUCCEEDED(IShellItem_GetDisplayName(it, SIGDN_FILESYSPATH, &p))) { post_own(narrow(p, "into ")); CoTaskMemFree(p); }
        IShellItem_Release(it);
    }
    IFileOpenDialog_Release(d);
}

// ---- This file's own thread ----

// While the button is held after something took hold of the mouse, look whether Windows shows the
// picture that hangs from the pointer during a drag. It cannot be told what kind of file it is.
enum { LOOK_FOR_DRAG = 7 };
static void CALLBACK held(HWINEVENTHOOK h, DWORD e, HWND w, LONG o, LONG c, DWORD t, DWORD ms) { (void)h; (void)e; (void)w; (void)o; (void)c; (void)t; (void)ms; if (g_drags && !g_carrying && left_down()) SetTimer(g_win, LOOK_FOR_DRAG, 60, NULL); }
static void look_for_drag(void) {
    if (!left_down() || g_carrying) { KillTimer(g_win, LOOK_FOR_DRAG); return; }
    HWND w = NULL;
    while ((w = FindWindowExW(NULL, w, L"SysDragImage", NULL)) && !IsWindowVisible(w)) {}
    if (!w) return;
    KillTimer(g_win, LOOK_FOR_DRAG);
    lock();
    g_dragged = true;
    unlock();
    post("drag");
}
void mg_drags(int32_t on) { g_drags = on != 0; }

static LRESULT CALLBACK on_message(HWND w, UINT m, WPARAM a, LPARAM b) {
    static POINT from, corner;
    static bool armed, tap, pic;
    if (m == g_bar_made && m) { show_icon(NIM_ADD); return 0; }
    switch (m) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_RBUTTONUP: post("options"); return 0;
    case WM_LBUTTONDOWN: {
        if (a & MK_CONTROL) { post("options"); return 0; }
        GetCursorPos(&from);
        lock();
        float x = (float)(from.x - g_px) / g_scale, y = (float)(from.y - g_py) / g_scale;
        // The card grows under the pointer, so a quick hand may hold any part of it: all of it can be
        // dragged out, and a button counts only when it is let go without having moved.
        int k = place_at(x, y);
        const wchar_t *one = k ? g_row[k - 1] : NULL;
        // In a row, which file it is gets settled now too.
        free(g_held);
        g_held = one ? *one ? _wcsdup(one) : NULL : g_result ? _wcsdup(g_result) : NULL;
        tap = in(g_button_box, x, y) || (one && !*one);
        pic = !tap && !one && g_result && in(g_result_box, x, y);
        armed = tap || pic || (g_result && in(g_card_box, x, y));
        g_moving = !armed;
        corner = (POINT){ g_px, g_py };
        unlock();
        SetCapture(w);
        return 0;
    }
    case WM_MOUSEMOVE: {
        POINT p;
        GetCursorPos(&p);
        if (!(a & MK_LBUTTON)) return 0;
        if (g_moving) { lock(); g_px = corner.x + p.x - from.x; g_py = corner.y + p.y - from.y; unlock(); SetWindowPos(w, NULL, corner.x + p.x - from.x, corner.y + p.y - from.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE); }
        // A hand that shakes a little while clicking is not dragging.
        else if (armed && g_held && hypot(p.x - from.x, p.y - from.y) > 4 * g_scale) { armed = false; ReleaseCapture(); carry_out(); }
        return 0;
    }
    case WM_LBUTTONUP:
        ReleaseCapture();
        if (armed && (tap || pic)) post(tap ? "tap" : "dismiss");
        armed = false;
        return 0;
    case WM_CAPTURECHANGED: lock(); g_moving = false; unlock(); return 0;
    case WM_TIMER: if (a == LOOK_FOR_DRAG) look_for_drag(); else if (a == WAIT_FOR_FILE) hand_on(); return 0;
    case WM_CLIPBOARDUPDATE: copied(); return 0;
    case WM_HOTKEY: case TELL_SETTINGS: post(m == WM_HOTKEY ? "options" : "menu options"); return 0;
    case WM_SETTINGCHANGE: if (b && !wcscmp((const wchar_t *)b, L"ImmersiveColorSet")) show_icon(NIM_MODIFY); return 0;
    case WM_DISPLAYCHANGE: g_replace = true; return 0;
    case WM_QUERYENDSESSION: return TRUE;
    case WM_ENDSESSION: case WM_CLOSE: if (m == WM_CLOSE || a) post("menu quit"); return 0;
    case TELL_TRAY: if (LOWORD(b) == WM_LBUTTONUP || LOWORD(b) == WM_RBUTTONUP) show_menu(); return 0;
    case TELL_COPY: return copy_file((const wchar_t *)b);
    case TELL_UNCOPY: uncopy(); return 0;
    case TELL_TRASH: return to_bin((const wchar_t *)b);
    case TELL_UNTRASH: return from_bin((const wchar_t *)b);
    case TELL_CHOOSE: choose_folder(); return 0;
    case TELL_REVEAL: { PIDLIST_ABSOLUTE id = NULL; if (SUCCEEDED(SHParseDisplayName((wchar_t *)b, NULL, &id, 0, NULL))) { SHOpenFolderAndSelectItems(id, 0, NULL, 0); CoTaskMemFree(id); } free((void *)b); return 0; }
    case TELL_OPEN: SHCreateDirectoryExW(NULL, (wchar_t *)b, NULL); ShellExecuteW(NULL, L"open", (wchar_t *)b, NULL, NULL, SW_SHOWNORMAL); free((void *)b); return 0;
    }
    return DefWindowProcW(w, m, a, b);
}

static void leave(void) { if (g_win) show_icon(NIM_DELETE); }

static DWORD WINAPI own_thread(void *ready) {
    OleInitialize(NULL);
    WNDCLASSW c = { .lpfnWndProc = on_message, .hInstance = GetModuleHandleW(NULL), .lpszClassName = kClass, .hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW) };
    RegisterClassW(&c);
    g_bar_made = RegisterWindowMessageW(L"TaskbarCreated");
    g_win = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kClass, L"Macrophage cell", WS_POPUP, 0, 0, 1, 1, NULL, NULL, c.hInstance, NULL);
    if (g_win) {
        RegisterDragDrop(g_win, &g_in);
        DWORD asked;
        CoRegisterClassObject(&kAsk, (IUnknown *)&g_make, CLSCTX_LOCAL_SERVER, REGCLS_MULTIPLEUSE, &asked);
        RegisterHotKey(g_win, 1, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'M');
        SetWinEventHook(EVENT_SYSTEM_CAPTURESTART, EVENT_SYSTEM_CAPTURESTART, NULL, held, 0, 0, WINEVENT_OUTOFCONTEXT);
        SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, NULL, fronted, 0, 0, WINEVENT_OUTOFCONTEXT);
        AddClipboardFormatListener(g_win);
        clear_old();
        show_icon(NIM_ADD);
        atexit(leave);
    }
    SetEvent(ready);
    MSG m;
    while (g_win && GetMessageW(&m, NULL, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    return 0;
}

static LRESULT tell(UINT what, const uint8_t *p, size_t n) { wchar_t *w = wide_path(p, n); LRESULT r = g_win ? SendMessageW(g_win, what, 0, (LPARAM)w) : -1; free(w); return r; }
void mg_uncopy(void) { if (g_win) SendMessageW(g_win, TELL_UNCOPY, 0, 0); }
int32_t mg_ours(void) { return g_win && GetClipboardOwner() == g_win; }
int32_t mg_copy(const uint8_t *p, size_t n) {
    uint8_t *q = malloc(n + 1);
    for (size_t i = 0; i < n; i++) q[i] = p[i] ? p[i] : '\n';
    int32_t r = (int32_t)tell(TELL_COPY, q, n);
    free(q);
    return r;
}
int32_t mg_trash(const uint8_t *p, size_t n) { return (int32_t)tell(TELL_TRASH, p, n); }
int32_t mg_untrash(const uint8_t *p, size_t n) { return (int32_t)tell(TELL_UNTRASH, p, n); }
// These may take a while, so nobody waits for them.
void mg_reveal(const uint8_t *p, size_t n) { PostMessageW(g_win, TELL_REVEAL, 0, (LPARAM)wide_path(p, n)); }
void mg_open(const uint8_t *p, size_t n) { PostMessageW(g_win, TELL_OPEN, 0, (LPARAM)wide_path(p, n)); }
void mg_choose(void) { PostMessageW(g_win, TELL_CHOOSE, 0, 0); }

// Gives 1 when Macrophage is running already, and shows the settings of that one.
static bool has_output(DWORD which) { HANDLE h = GetStdHandle(which); return h && h != INVALID_HANDLE_VALUE; }

// The program is linked without a console, so that opening it shows no black window. Asked for a
// line of text in a terminal, it borrows that one. Never otherwise: closing the terminal would end it.
__attribute__((constructor)) static void borrow_console(void) {
    const wchar_t *line = GetCommandLineW();
    if (!wcsstr(line, L" --version") && !wcsstr(line, L" --convert")) return;
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE), err = GetStdHandle(STD_ERROR_HANDLE);
    bool had_out = has_output(STD_OUTPUT_HANDLE), had_err = has_output(STD_ERROR_HANDLE);
    if ((had_out && had_err) || !AttachConsole(ATTACH_PARENT_PROCESS)) return;
    HANDLE con = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    SetStdHandle(STD_OUTPUT_HANDLE, had_out ? out : con);
    SetStdHandle(STD_ERROR_HANDLE, had_err ? err : con);
}

static int32_t attach(uint64_t host, const uint8_t *code, size_t n);
int32_t mg_attach(uint64_t host, const uint8_t *code, size_t n) {
    int32_t r = attach(host, code, n);
    // Nobody would see why it did not start.
    if (r < 0 && !has_output(STD_ERROR_HANDLE)) {
        wchar_t w[500];
        _snwprintf(w, 500, L"macrophage could not start: %hs", g_why);
        w[499] = 0;
        MessageBoxW(NULL, w, L"macrophage", MB_OK | MB_ICONERROR);
    }
    return r;
}

// Blood makes all its windows of one kind, and gives that kind no icon. The settings and their button
// in the taskbar show the one in the program, which is not there when it was built without build-windows.ps1.
static void dress(HWND w) {
    HINSTANCE me = GetModuleHandleW(NULL);
    HANDLE large = LoadImageW(me, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_SHARED);
    HANDLE little = LoadImageW(me, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED);
    if (large) SetClassLongPtrW(w, GCLP_HICON, (LONG_PTR)large);
    if (little) SetClassLongPtrW(w, GCLP_HICONSM, (LONG_PTR)little);
}

static int32_t attach(uint64_t host, const uint8_t *code, size_t n) {
    CreateMutexW(NULL, FALSE, L"Local\\Macrophage");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND other = FindWindowW(kClass, NULL);
        DWORD pid = 0;
        // Not when Windows started this one for a right-click: the other gets the files.
        if (other && !wcsstr(GetCommandLineW(), L" -Embedding")) { GetWindowThreadProcessId(other, &pid); AllowSetForegroundWindow(pid); PostMessageW(other, TELL_SETTINGS, 0, 0); }
        return 1;
    }
    g_labels = blood_win_hwnd_for_host(host);
    dress(g_labels);
    char *msl = malloc(n + 1);
    memcpy(msl, code, n);
    msl[n] = 0;
    int32_t r = start_gpu(msl);
    free(msl);
    if (r) return r;
    HANDLE ready = CreateEventW(NULL, TRUE, FALSE, NULL), t = CreateThread(NULL, 0, own_thread, ready, 0, NULL);
    if (t) { WaitForSingleObject(ready, INFINITE); CloseHandle(t); }
    CloseHandle(ready);
    return g_win ? 0 : fail("no window", HRESULT_FROM_WIN32(GetLastError()));
}

// ---- Folders ----

static const GUID kScreenshots = { 0xb7bede81, 0xdf94, 0x4682, { 0xa7, 0xd8, 0x57, 0xa5, 0x26, 0x20, 0xb8, 0x6f } };
int64_t mg_folder(uint8_t *out, size_t cap) {
    PWSTR p = NULL;
    int64_t n = 0;
    // The Snipping Tool and Windows+Print Screen both save there. The folder is made if it is missing.
    if (SUCCEEDED(SHGetKnownFolderPath(&kScreenshots, KF_FLAG_CREATE, NULL, &p))) { char *s = narrow(p, ""); n = give(s, out, cap); free(s); }
    CoTaskMemFree(p);
    return n;
}

int64_t mg_fonts(uint8_t *out, size_t cap) {
    wchar_t w[4096] = { 0 };
    GetModuleFileNameW(NULL, w, 4000);
    wchar_t *cut = wcsrchr(w, L'\\');
    wcscpy(cut ? cut : w, L"\\fonts");
    char *s = narrow(w, "");
    int64_t n = give(s, out, cap);
    free(s);
    return n;
}

static HANDLE g_change = INVALID_HANDLE_VALUE, g_waiting;
static void CALLBACK changed(void *h, BOOLEAN late) { (void)late; post("stir"); FindNextChangeNotification(h); }
int32_t mg_watch(const uint8_t *p, size_t n) {
    if (g_waiting) UnregisterWaitEx(g_waiting, INVALID_HANDLE_VALUE);
    if (g_change != INVALID_HANDLE_VALUE) FindCloseChangeNotification(g_change);
    g_waiting = NULL;
    g_change = INVALID_HANDLE_VALUE;
    g_catch = n > 0;
    if (!n) return 0;
    wchar_t *w = wide_path(p, n);
    g_change = FindFirstChangeNotificationW(w, FALSE, FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE);
    free(w);
    return g_change != INVALID_HANDLE_VALUE && RegisterWaitForSingleObject(&g_waiting, g_change, changed, g_change, INFINITE, WT_EXECUTEDEFAULT) ? 0 : -1;
}

// Windows does not mark screenshots. The folder is only for them, so every picture made just now counts.
int32_t mg_shot(const uint8_t *p, size_t n) {
    wchar_t *w = wide_path(p, n);
    WIN32_FILE_ATTRIBUTE_DATA d;
    BOOL ok = GetFileAttributesExW(w, GetFileExInfoStandard, &d) && !(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
    HANDLE f = ok ? CreateFileW(w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL) : INVALID_HANDLE_VALUE;
    bool busy = ok && f == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION;
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    uint64_t a = now_ticks(), b = ok ? ticks(d.ftCreationTime) : 0;
    int32_t r = ok && (a < b || a - b < 300ull * 10000000) ? busy ? 2 : 1 : 0;
    // A file still being written is asked about again.
    if (r == 1 && had_already(w, b)) r = 0;
    free(w);
    return r;
}

static const wchar_t kRun[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
int32_t mg_login(int32_t on) {
    if (on == 1) {
        wchar_t exe[4096] = { 0 }, line[4100];
        GetModuleFileNameW(NULL, exe, 4000);
        _snwprintf(line, 4100, L"\"%ls\"", exe);
        RegSetKeyValueW(HKEY_CURRENT_USER, kRun, L"Macrophage", REG_SZ, line, (DWORD)((wcslen(line) + 1) * sizeof(wchar_t)));
    }
    if (on == 0) RegDeleteKeyValueW(HKEY_CURRENT_USER, kRun, L"Macrophage");
    return RegGetValueW(HKEY_CURRENT_USER, kRun, L"Macrophage", RRF_RT_REG_SZ, NULL, NULL, NULL) == ERROR_SUCCESS;
}

// ---- HEIC, the photos of an iPhone ----

typedef struct { uint8_t *px, *icc; size_t n, m; } Photo;

// Windows reads them with two parts from its Store: one for the file, one for the HEVC film frames in it.
uint64_t mg_photo_open(const uint8_t *p, size_t n, uint64_t most, uint32_t *about, size_t an) {
    if (an < 4 || n > 0x7fffffff) return 0;
    IWICImagingFactory *f = pictures();
    IWICStream *s = NULL;
    IWICBitmapDecoder *d = NULL;
    IWICBitmapFrameDecode *one = NULL;
    IWICBitmapSource *rgba = NULL;
    IWICColorContext *c = NULL;
    Photo *out = NULL;
    UINT w = 0, h = 0, m = 0, many = 0;
    about[0] = 0;
    if (!f || FAILED(IWICImagingFactory_CreateStream(f, &s)) || FAILED(IWICStream_InitializeFromMemory(s, (BYTE *)p, (DWORD)n))) goto end;
    HRESULT hr = IWICImagingFactory_CreateDecoderFromStream(f, (IStream *)s, NULL, WICDecodeMetadataCacheOnDemand, &d);
    // Is it the file, or can nothing here open such files?
    if (FAILED(hr) && FAILED(IWICImagingFactory_CreateDecoder(f, &GUID_ContainerFormatHeif, NULL, &d))) about[0] = 2;
    if (SUCCEEDED(hr)) hr = IWICBitmapDecoder_GetFrame(d, 0, &one);
    if (SUCCEEDED(hr)) hr = IWICBitmapFrameDecode_GetSize(one, &w, &h);
    if (SUCCEEDED(hr) && (!w || !h || (uint64_t)w * h > most)) goto end;
    if (SUCCEEDED(hr)) hr = WICConvertBitmapSource(&GUID_WICPixelFormat32bppRGBA, (IWICBitmapSource *)one, &rgba);
    if (SUCCEEDED(hr)) {
        out = calloc(1, sizeof *out);
        out->n = (size_t)w * h * 4;
        out->px = malloc(out->n);
        hr = out->px ? IWICBitmapSource_CopyPixels(rgba, NULL, w * 4, (UINT)out->n, out->px) : E_OUTOFMEMORY;
    }
    if (FAILED(hr)) {
        if ((uint32_t)hr == 0xC00D5212) about[0] = 1;   // MF_E_TOPO_CODEC_NOT_FOUND: no reader for HEVC
        if (out) { free(out->px); free(out); out = NULL; }
        goto end;
    }
    if (SUCCEEDED(IWICImagingFactory_CreateColorContext(f, &c)) && SUCCEEDED(IWICBitmapFrameDecode_GetColorContexts(one, 1, &c, &many)) && many) {
        WICColorContextType kind = WICColorContextUninitialized;
        if (SUCCEEDED(IWICColorContext_GetType(c, &kind)) && kind == WICColorContextProfile && SUCCEEDED(IWICColorContext_GetProfileBytes(c, 0, NULL, &m)) && m && m < 4000000
            && (out->icc = malloc(m)) && SUCCEEDED(IWICColorContext_GetProfileBytes(c, m, out->icc, &m))) out->m = m;
    }
    // It comes upright: Windows has turned it as the file says.
    about[0] = w; about[1] = h; about[2] = 1; about[3] = (uint32_t)out->m;
end:
    if (c) IWICColorContext_Release(c);
    if (rgba) IWICBitmapSource_Release(rgba);
    if (one) IWICBitmapFrameDecode_Release(one);
    if (d) IWICBitmapDecoder_Release(d);
    if (s) IWICStream_Release(s);
    if (f) IWICImagingFactory_Release(f);
    return (uint64_t)(uintptr_t)out;
}

void mg_photo_take(uint64_t photo, uint8_t *px, size_t n, uint8_t *icc, size_t m) {
    Photo *o = (Photo *)(uintptr_t)photo;
    if (o->n) memcpy(px, o->px, MIN(n, o->n));
    if (o->m) memcpy(icc, o->icc, MIN(m, o->m));
    free(o->px); free(o->icc); free(o);
}
