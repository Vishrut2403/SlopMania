// Sits between the game and libGLESv2.so. The game's library is patched to load this
// instead; every GL call not defined here resolves to the real driver through our own
// dependency on libGLESv2.so.
#include "pvrtc.h"
#include "etc2.h"
typedef unsigned GLenum; typedef int GLint;
void *dlopen(const char *, int); void *dlsym(void *, const char *);
int __android_log_print(int, const char *, const char *, ...);
size_t strlen(const char *); char *strstr(const char *, const char *); int memcmp(const void *, const void *, size_t);
int clock_gettime(int, long *); int pthread_create(long *, const void *, void *(*)(void *), void *), pthread_detach(long), sem_init(long *, int, unsigned), sem_wait(long *), sem_post(long *); long sysconf(int);
void glGetIntegerv(GLenum, GLint *); void glTexImage2D(GLenum, GLint, GLint, GLint, GLint, GLint, GLenum, GLenum, const void *);
#define LOG(...) __android_log_print(4, "PVRShim", __VA_ARGS__)
#define PVRTC_EXT " GL_IMG_texture_compression_pvrtc "

static void *real(const char *name) {
    static void *lib; if (!lib) lib = dlopen("libGLESv2.so", 2);
    void *f = lib ? dlsym(lib, name) : 0; if (!f) LOG("missing real %s", name);
    return f;
}

__attribute__((visibility("default"))) const uint8_t *glGetString(GLenum name) {
    static const uint8_t *(*fn)(GLenum); static char *ext;
    if (!fn && !(fn = real("glGetString"))) return 0;
    const uint8_t *s = fn(name);
    if (name != 0x1F03 /* GL_EXTENSIONS */ || !s) { LOG("glGetString(%x) = %s", name, s ? (const char *)s : "null"); return s; }
    if (ext) return (const uint8_t *)ext;
    size_t n = strlen((const char *)s); char *e = malloc(n + sizeof PVRTC_EXT); if (!e) return s;
    memcpy(e, s, n); memcpy(e + n, PVRTC_EXT, sizeof PVRTC_EXT);
    // Hide the other formats so the engine can only pick its PVRTC data.
    static const char *const hide[] = {"GL_OES_compressed_ETC1_RGB8_texture", "GL_EXT_texture_compression_s3tc"};
    for (int i = 0; i < 2; i++) for (char *p = e; (p = strstr(p, hide[i])); p++) p[3] = 'x';
    LOG("extensions patched"); return (const uint8_t *)(ext = e);
}

// One texture level being converted. Threads grab a few block rows at a time.
typedef struct { pvr_tex t; uint8_t *out; int etc, failed; uint32_t next; void (*work)(void *, uint32_t, uint32_t); } job;
#define BAND 4

static void unpack(void *p, uint32_t a, uint32_t b) { pvr_blocks(&((job *)p)->t, a, b); }
static void convert(void *p, uint32_t a, uint32_t b) {
    job *j = p; const uint32_t w = j->t.w, h = j->t.h; a *= 4; b *= 4; if (b > h) b = h; if (a >= b) return;
    if (!j->etc) { pvr_rows(&j->t, a, b, j->out + (size_t)a * w * 4); return; }
    uint8_t *px = malloc((size_t)w * (b - a) * 4); if (!px) { __atomic_store_n(&j->failed, 1, __ATOMIC_RELAXED); return; }
    pvr_rows(&j->t, a, b, px);
    for (uint32_t y = a; y < b; y += 4) etc_row(px + (size_t)(y - a) * w * 4, w, b - y < 4 ? b - y : 4, !j->t.opaque, j->out + y / 4 * etc_size(w, 4, !j->t.opaque));
    free(px);
}
// Helper threads are started once and sleep between textures: starting them each time costs more than a small level does.
static job *now; static long wake[2], done[2]; // sem_t: 4 bytes on 32-bit, 16 on 64-bit
static void help(void) {
    job *j = now; uint32_t a;
    while ((a = __atomic_fetch_add(&j->next, BAND, __ATOMIC_RELAXED)) < j->t.ny) j->work(j, a, a + BAND < j->t.ny ? a + BAND : j->t.ny);
}
static void *helper(void *p) { for (;;) { while (sem_wait(wake)) {} help(); sem_post(done); } return p; }

// Runs work over every block row and waits for it. GL uploads come from one thread at a time.
static void spread(job *j, void (*work)(void *, uint32_t, uint32_t)) {
    static int helpers = -1; long id; now = j; j->next = 0; j->work = work;
    if (helpers < 0) {
        int want = sysconf(97 /* _SC_NPROCESSORS_ONLN */) - 1; if (want > 7) want = 7;
        sem_init(wake, 0, 0); sem_init(done, 0, 0); helpers = 0;
        while (helpers < want && !pthread_create(&id, 0, helper, 0)) { pthread_detach(id); helpers++; }
    }
    int n = j->t.w * j->t.h >= 128 * 128 ? helpers : 0;
    for (int i = 0; i < n; i++) sem_post(wake);
    help(); for (int i = 0; i < n; i++) while (sem_wait(done)) {}
}

static int has_etc2(void) {
    GLint n = 0, f[256]; glGetIntegerv(0x86A2, &n); if (n < 1 || n > 256) return 0;
    glGetIntegerv(0x86A3, f); int hit = 0; for (int i = 0; i < n; i++) hit |= (f[i] == 0x9274) | (f[i] == 0x9278) << 1;
    return hit == 3;
}

__attribute__((visibility("default"))) void glCompressedTexImage2D(GLenum target, GLint level, GLenum fmt, GLint w, GLint h, GLint border, GLint size, const void *data) {
    static void (*fn)(GLenum, GLint, GLenum, GLint, GLint, GLint, GLint, const void *);
    static unsigned count, kib, us; static int etc = -1;
    if (!fn && !(fn = real("glCompressedTexImage2D"))) return;
    if (fmt < 0x8C00 || fmt > 0x8C03 || w < 1 || h < 1 || w > 4096 || h > 4096 || w & (w - 1) || h & (h - 1)) {
        LOG("passing through fmt %x %dx%d", fmt, w, h); fn(target, level, fmt, w, h, border, size, data); return; }
    if (etc < 0) { etc = has_etc2(); LOG("textures become %s", etc ? "ETC2" : "RGBA8888"); }
    const int bpp = fmt & 1 ? 2 : 4, opaque = fmt < 0x8C02; const size_t bytes = etc ? etc_size(w, h, !opaque) : (size_t)w * h * 4;
    job j = {.etc = etc}; long t0[2], t1[2]; clock_gettime(1, t0);
    if (data) {
        if (size < 0 || (size_t)size < pvr_size(w, h, bpp)) { LOG("short data fmt %x %dx%d size %d", fmt, w, h, size); return; }
        if (!(j.out = malloc(bytes)) || !pvr_open(&j.t, data, w, h, bpp, opaque)) { free(j.out); LOG("out of memory at %u KiB", kib); return; }
        spread(&j, unpack); spread(&j, convert); pvr_close(&j.t);
        if (j.failed) { free(j.out); LOG("out of memory at %u KiB", kib); return; }
    }
    clock_gettime(1, t1); us += (t1[0] - t0[0]) * 1000000 + (t1[1] - t0[1]) / 1000;
    if (etc) fn(target, level, opaque ? 0x9274 : 0x9278, w, h, border, bytes, j.out);
    else glTexImage2D(target, level, 0x1908, w, h, border, 0x1908, 0x1401, j.out);
    free(j.out); kib += (bytes + 1023) / 1024;
    if (++count % 200 == 1) LOG("%u levels, %u KiB uploaded, %u ms converting; fmt %x level %d %dx%d", count, kib, us / 1000, fmt, level, w, h);
}
