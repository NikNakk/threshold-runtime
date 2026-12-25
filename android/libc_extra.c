// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
// Bionic imports Klepton does not serve yet, supplied through kl_shim_override
// so the Klepton sources stay unmodified. Found by QXR_IMPORT_AUDIT over the
// SourceVR 0.1.28 graph.
//
// Pure functions are host libc: wchar_t is 32-bit and these signatures are
// identical on Android LP64 and Darwin arm64. Anything that touches a path or
// a FILE goes through Klepton's own shim for the base function, so its path
// translation and FILE handling still apply.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>
#include <wctype.h>
#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <sys/stat.h>
#include <zlib.h>

extern void *(*kl_shim_override)(const char *name);
extern void *kl_shim_lookup(const char *name);
static void *(*previous)(const char *name);

static void *shim(const char *name) {
    // The base functions below are always Klepton's tiers, never this override.
    void *(*saved)(const char *) = kl_shim_override;
    kl_shim_override = NULL;
    void *fn = kl_shim_lookup(name);
    kl_shim_override = saved;
    return fn;
}

static wchar_t *x_wcscat(wchar_t *d, const wchar_t *s) { return wcscat(d, s); }
static wchar_t *x_wcsstr(const wchar_t *h, const wchar_t *n) { return wcsstr(h, n); }
static int x_wcscasecmp(const wchar_t *a, const wchar_t *b) { return wcscasecmp(a, b); }
static int x_wcsncasecmp(const wchar_t *a, const wchar_t *b, size_t n) { return wcsncasecmp(a, b, n); }
static size_t x_wcslcpy(wchar_t *d, const wchar_t *s, size_t n) { return wcslcpy(d, s, n); }
static size_t x_wcslcat(wchar_t *d, const wchar_t *s, size_t n) { return wcslcat(d, s, n); }
static int x_isblank(int c) { return isblank(c); }
static long x_lround(double v) { return lround(v); }
static long x_lroundf(float v) { return lroundf(v); }
static long x_labs(long v) { return labs(v); }
static long long x_llabs(long long v) { return llabs(v); }
// struct tm has the same LP64 layout (nine ints, tm_gmtoff, tm_zone) on both.
static char *x_asctime(const struct tm *t) { return asctime(t); }
static void x_Exit(int status) { _Exit(status); }

// FORTIFY wrappers: check the destination size, then call Klepton's base shim.
static size_t x_fread_chk(void *buf, size_t buf_size, size_t size, size_t count, void *file) {
    if (size && count > buf_size / size) abort();
    size_t (*base)(void *, size_t, size_t, void *) = shim("fread");
    return base(buf, size, count, file);
}

static ssize_t x_readlink_chk(const char *path, char *buf, size_t size, size_t buf_size) {
    if (size > buf_size) abort();
    ssize_t (*base)(const char *, char *, size_t) = shim("readlink");
    return base(path, buf, size);
}

// bionic LP64 statfs64 is the same 120-byte struct as statfs.
static int x_statfs64(const char *path, void *out) {
    int (*base)(const char *, void *) = shim("statfs");
    return base(path, out);
}

static char *x_tmpnam(char *s) { (void)s; return NULL; }

static int x_execlp(const char *file, const char *arg, ...) {
    (void)file; (void)arg;
    errno = ENOSYS;
    return -1;
}

static char *x_getcwd_chk(char *buf, size_t size, size_t buf_size) {
    if (size > buf_size) abort();
    char *(*base)(char *, size_t) = shim("getcwd");
    return base(buf, size);
}

static unsigned x_umask_chk(unsigned mode) {
    if (mode & ~0777u) abort();
    return umask((mode_t)mode);
}

// off_t is 64-bit on Android LP64, so this is the same call as AAsset_seek64.
static int64_t x_AAsset_seek(void *asset, int64_t offset, int whence) {
    int64_t (*base)(void *, int64_t, int) = shim("AAsset_seek64");
    return base(asset, offset, whence);
}

static int x_android_log_buf_write(int buffer, int priority, const char *tag, const char *text) {
    (void)buffer;
    int (*base)(int, const char *, const char *) = shim("__android_log_write");
    return base(priority, tag, text);
}

static const char *x_zError(int code) { return zError(code); }

// zlib's gz* family over a descriptor from Klepton's open(), so the guest path
// is translated the same way as every other file the guest opens.
static gzFile x_gzopen(const char *path, const char *mode) {
    int (*base_open)(const char *, int, ...) = shim("open");
    int flags = strchr(mode, 'w') ? 0x241 /* O_WRONLY|O_CREAT|O_TRUNC (bionic) */ :
                strchr(mode, 'a') ? 0x441 /* O_WRONLY|O_CREAT|O_APPEND */ : 0;
    int fd = base_open(path, flags, 0644);
    if (fd < 0) return NULL;
    gzFile file = gzdopen(fd, mode);
    if (!file) close(fd);
    return file;
}
static int x_gzwrite(gzFile f, const void *b, unsigned n) { return gzwrite(f, b, n); }
static int x_gzclose(gzFile f) { return gzclose(f); }

// ---- wide formatters --------------------------------------------------------
// Klepton forwards vswprintf/swscanf raw (an AAPCS64 va_list read as Darwin's
// char * va_list prints garbage) and stubs swprintf to an empty string. Its
// marshaller (kl_va.c) walks a narrow format; wide conversion specifiers are
// ASCII, so a narrowed copy of the format drives it. %S/%C become %ls/%lc's
// argument classes (a pointer and an int).
typedef struct kl_va kl_va;
extern size_t kl_va_marshal(const char *fmt, kl_va *src, void *dst, size_t cap, int mode);
enum { MARSHAL_PRINTF = 0, MARSHAL_SCANF = 1 };

static int narrow_format(const wchar_t *wide, char *out, size_t cap) {
    size_t i = 0;
    for (; wide[i]; i++) {
        if (i + 1 >= cap) return -1;
        wchar_t c = wide[i];
        out[i] = c == L'S' ? 's' : c == L'C' ? 'c' : c < 128 ? (char)c : '?';
    }
    out[i] = 0;
    return 0;
}

static int marshal_wide(const wchar_t *fmt, kl_va *va, char *m, size_t cap, int mode) {
    char narrow[1024];
    if (narrow_format(fmt, narrow, sizeof narrow)) return -1;
    return kl_va_marshal(narrow, va, m, cap, mode) == (size_t)-1 ? -1 : 0;
}

static int x_vswprintf(wchar_t *s, size_t n, const wchar_t *fmt, kl_va *va) {
    char m[512] __attribute__((aligned(16)));
    if (marshal_wide(fmt, va, m, sizeof m, MARSHAL_PRINTF)) { if (s && n) s[0] = 0; return -1; }
    return vswprintf(s, n, fmt, (va_list)m);
}

int qxh_swprintf(wchar_t *s, size_t n, const wchar_t *fmt, kl_va *va) { return x_vswprintf(s, n, fmt, va); }

int qxh_swscanf(const wchar_t *s, const wchar_t *fmt, kl_va *va) {
    char m[512] __attribute__((aligned(16)));
    if (marshal_wide(fmt, va, m, sizeof m, MARSHAL_SCANF)) return -1;
    return vswscanf(s, fmt, (va_list)m);
}

extern int qxv_swprintf(wchar_t *, size_t, const wchar_t *, ...);
extern int qxv_swscanf(const wchar_t *, const wchar_t *, ...);

extern void *qxr_gl_caps_lookup(const char *name);
extern void *qxr_sourcevr_shader_probe_lookup(const char *name);

static void *table_lookup(const char *name) {
    static const struct { const char *name; void *fn; } table[] = {
        {"wcscat", (void *)x_wcscat}, {"wcsstr", (void *)x_wcsstr},
        {"wcscasecmp", (void *)x_wcscasecmp}, {"wcsncasecmp", (void *)x_wcsncasecmp},
        {"wcslcpy", (void *)x_wcslcpy}, {"wcslcat", (void *)x_wcslcat},
        {"isblank", (void *)x_isblank}, {"lround", (void *)x_lround}, {"lroundf", (void *)x_lroundf},
        {"labs", (void *)x_labs}, {"llabs", (void *)x_llabs},
        {"asctime", (void *)x_asctime}, {"_Exit", (void *)x_Exit},
        {"__fread_chk", (void *)x_fread_chk}, {"__readlink_chk", (void *)x_readlink_chk},
        {"__getcwd_chk", (void *)x_getcwd_chk}, {"__umask_chk", (void *)x_umask_chk},
        {"AAsset_seek", (void *)x_AAsset_seek}, {"__android_log_buf_write", (void *)x_android_log_buf_write},
        {"zError", (void *)x_zError},
        {"statfs64", (void *)x_statfs64}, {"tmpnam", (void *)x_tmpnam}, {"execlp", (void *)x_execlp},
        {"gzopen", (void *)x_gzopen}, {"gzwrite", (void *)x_gzwrite}, {"gzclose", (void *)x_gzclose},
        {"vswprintf", (void *)x_vswprintf}, {"swprintf", (void *)qxv_swprintf}, {"swscanf", (void *)qxv_swscanf},
    };
    for (size_t i = 0; i < sizeof table / sizeof *table; i++)
        if (!strcmp(name, table[i].name)) return table[i].fn;
    return NULL;
}

static void *extra(const char *name) {
    if (previous) { void *fn = previous(name); if (fn) return fn; }
    void *shader_probe = qxr_sourcevr_shader_probe_lookup(name);
    if (shader_probe) return shader_probe;
    if ((name[0] == 'g' && name[1] == 'l') || !strcmp(name, "eglGetProcAddress") || !strcmp(name, "eglMakeCurrent")) {
        void *caps = qxr_gl_caps_lookup(name);
        if (caps) return caps;
    }
    return table_lookup(name);
}

void qxr_install_libc_extras(void) {
    // QXR_LIBC_EXTRAS=0 leaves Klepton's own answers, as a diagnostic control.
    const char *enabled = getenv("QXR_LIBC_EXTRAS");
    if (enabled && enabled[0] == '0') return;
    if (kl_shim_override == extra) return;
    previous = kl_shim_override;
    kl_shim_override = extra;
}

// Unity guests run on Klepton's own answers; this only supplies the plain C functions it has none
// for, so nothing an existing game already gets changes (and the GL list stays Klepton's).
//
// readdir is the exception. Guests clear errno, call it, and read errno to tell the end of a folder
// from a failure, but Klepton's __errno() hands out a copy: the guest's zero never reaches Darwin's
// errno, and an old unrelated error reads back as a failed listing (IL2CPP asserts on it).
static void *x_readdir(void *dir) {
    void *(*base)(void *) = shim("readdir");
    errno = 0;
    return base(dir);
}

static void *missing_only(const char *name) {
    if (!strcmp(name, "readdir")) return (void *)x_readdir;
    void *fn = previous ? previous(name) : NULL;
    if (!fn) fn = shim(name);
    return fn ? fn : table_lookup(name);
}

void qxr_install_missing_libc(void) {
    if (kl_shim_override == missing_only || kl_shim_override == extra) return;
    previous = kl_shim_override;
    kl_shim_override = missing_only;
}
