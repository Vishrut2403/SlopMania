// Sits between the game and libGLESv2.so. The game's library is patched to load this
// instead; every GL call not defined here resolves to the real driver through our own
// dependency on libGLESv2.so.
#include "pvrtc.h"
typedef unsigned GLenum; typedef int GLint;
void *dlopen(const char *, int); void *dlsym(void *, const char *);
int __android_log_print(int, const char *, const char *, ...);
size_t strlen(const char *); char *strstr(const char *, const char *); int memcmp(const void *, const void *, size_t);
void glTexImage2D(GLenum, GLint, GLint, GLint, GLint, GLint, GLenum, GLenum, const void *);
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

__attribute__((visibility("default"))) void glCompressedTexImage2D(GLenum target, GLint level, GLenum fmt, GLint w, GLint h, GLint border, GLint size, const void *data) {
    static void (*fn)(GLenum, GLint, GLenum, GLint, GLint, GLint, GLint, const void *);
    static unsigned count, kib;
    if (fmt >= 0x8C00 && fmt <= 0x8C03 && w > 0 && h > 0 && w <= 4096 && h <= 4096 && !(w & (w - 1)) && !(h & (h - 1))) {
        int bpp = fmt & 1 ? 2 : 4; uint8_t *px = 0;
        if (data) {
            if (size < 0 || (size_t)size < pvr_size(w, h, bpp)) { LOG("short data fmt %x %dx%d size %d", fmt, w, h, size); return; }
            // Known limit: RGBA8888 is 8-16x bigger than PVRTC; re-encode to ETC2 if the memory log shows trouble
            px = malloc((size_t)w * h * 4);
            if (!px || !pvr_decode(data, w, h, bpp, fmt < 0x8C02, px)) { free(px); LOG("out of memory at %u KiB", kib); return; }
        }
        glTexImage2D(target, level, 0x1908, w, h, border, 0x1908, 0x1401, px); free(px);
        kib += (unsigned)w * h / 256;
        if (++count % 200 == 1) LOG("%u levels, %u KiB uploaded; fmt %x level %d %dx%d", count, kib, fmt, level, w, h);
        return;
    }
    LOG("passing through fmt %x %dx%d", fmt, w, h);
    if (!fn) fn = real("glCompressedTexImage2D");
    if (fn) fn(target, level, fmt, w, h, border, size, data);
}
