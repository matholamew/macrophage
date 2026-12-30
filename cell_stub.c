#define _GNU_SOURCE
// Linux has no cell window yet. This stand-in keeps the rest of the app running there, so that the
// options, the hunt for screenshots, the conversion and the timing can be checked. Lines written to
// the file named by MG_EVENTS arrive as events; MG_FOLDER is the "screenshot" folder.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static uint64_t g_poses;
static int g_login;
static int64_t put(uint8_t *out, size_t cap, const char *s) { size_t n = s ? strlen(s) : 0; if (n > cap) n = cap; memcpy(out, s, n); return (int64_t)n; }
#define SAY(...) (printf(__VA_ARGS__), fflush(stdout))
int32_t mg_attach(uint64_t h, const uint8_t *s, size_t n) { (void)h; (void)s; return n > 0 ? 0 : -1; }
int32_t mg_pose(const uint8_t *f, size_t fn, const uint8_t *p, size_t pn, const float *q, size_t qn) { (void)f; (void)fn; (void)p; (void)pn; (void)q; (void)qn; g_poses++; const char *h = getenv("MG_HOVER"); return (getenv("MG_BUTTON") ? 2 : 0) | (h ? 1 | atoi(h) << 2 : 0); }
int32_t mg_picture(int32_t slot, const uint8_t *p, size_t n) { SAY("picture %d %.*s\n", slot, (int)n, p); return 0; }
void mg_result(const uint8_t *p, size_t n) { if (n) SAY("result %.*s\n", (int)n, p); }
int64_t mg_poll(uint8_t *out, size_t cap) {
    static char text[8192];
    static char *at;
    if (!at || !*at) {
        const char *name = getenv("MG_EVENTS");
        FILE *f = name ? fopen(name, "r") : NULL;
        if (!f) return 0;
        text[fread(text, 1, sizeof text - 1, f)] = 0;
        fclose(f);
        unlink(name);
        at = text;
    }
    char *line = strsep(&at, "\n");
    return line && *line ? put(out, cap, line) : 0;
}
int64_t mg_error(uint8_t *out, size_t n) { (void)out; (void)n; return 0; }
uint64_t mg_frames(void) { return g_poses; }
int64_t mg_folder(uint8_t *out, size_t cap) { const char *d = getenv("MG_FOLDER"); return put(out, cap, d ? d : "/tmp"); }
int32_t mg_watch(const uint8_t *p, size_t n) { SAY("watch %.*s\n", (int)n, p); return 0; }
int32_t mg_shot(const uint8_t *p, size_t n) { return memmem(p, n, "Screenshot", 10) != NULL; }
int32_t mg_trash(const uint8_t *p, size_t n) { SAY("trash %.*s\n", (int)n, p); return 0; }
void mg_menu(const uint8_t *p, size_t n) { SAY("menu\n%.*s\n", (int)n, p); }
void mg_place(int32_t c) { SAY("corner %d\n", c); }
void mg_open(const uint8_t *p, size_t n) { SAY("open %.*s\n", (int)n, p); }
int32_t mg_login(int32_t on) { if (on >= 0) g_login = on; return g_login; }
void mg_drags(int32_t on) { SAY("drags %d\n", on); }
int64_t mg_fonts(uint8_t *out, size_t cap) { const char *d = getenv("MG_FONTS"); return put(out, cap, d ? d : "fonts"); }
int32_t mg_copy(const uint8_t *p, size_t n) { SAY("copy %.*s\n", (int)n, p); return 0; }
void mg_reveal(const uint8_t *p, size_t n) { SAY("reveal %.*s\n", (int)n, p); }
int32_t mg_untrash(const uint8_t *p, size_t n) { SAY("untrash %.*s\n", (int)n, p); return 0; }
void mg_choose(void) { SAY("choose\n"); }
