#!/usr/bin/env python3
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
"""Build-only Klepton adapters; never edit the adopted checkout."""
from pathlib import Path
import sys


def replace_once(text, old, new):
    if text.count(old) != 1:
        raise ValueError('Klepton APK adapter needs review: source anchor changed')
    return text.replace(old, new, 1)


def prepare(source, destination):
    text = source.read_text()
    if source.name == 'kl_ndk.c':
        text = replace_once(text,
            'typedef struct { FILE *f; int64_t len; void *buf; char path[1200]; } kl_asset;',
            'typedef struct { FILE *f; int64_t len; void *buf; char path[1200]; void *mapping; size_t mapping_size; } kl_asset;')
        text = replace_once(text, '    if (a->buf) return a->buf;', '''    if (a->buf) return a->buf;
    a->buf = qapk_asset_buffer(a->path, &a->mapping, &a->mapping_size);
    if (a->buf) return a->buf;''')
        text = replace_once(text, '    int fd = open(a->path, O_RDONLY | O_CLOEXEC);', '''    if (qapk_contains_path(a->path))
        return qapk_asset_fd(a->path, out_start, out_len);
    int fd = open(a->path, O_RDONLY | O_CLOEXEC);''')
        text = replace_once(text, '    free(a->buf);', '''    if (a->mapping) munmap(a->mapping, a->mapping_size);
    else free(a->buf);''')
        text = replace_once(text, '    N("AAsset_openFileDescriptor", kl_AAsset_openFileDescriptor),', '''    N("AAsset_openFileDescriptor", kl_AAsset_openFileDescriptor),
    N("AAsset_openFileDescriptor64", kl_AAsset_openFileDescriptor),''')
    elif source.name in ('kl_jni_services.c', 'kl_jni_window.c'):
        # These decoded sidecars live outside the mounted asset namespace.
        # Build their host paths directly: assets/../ is deliberately rejected
        # by the archive IO layer, even when the sidecar exists on disk.
        sidecars = (('apktool.yml', 1), ('AndroidManifest.xml', 2)) if source.name == 'kl_jni_services.c' else (('AndroidManifest.xml', 1),)
        for name, occurrences in sidecars:
            old = f'snprintf(path, sizeof path, "%s/../{name}", g_assets_dir);'
            if text.count(old) != occurrences:
                raise ValueError('Klepton metadata adapter needs review: source anchor changed')
            text = text.replace(old,
                f'snprintf(path, sizeof path, "%.*s/{name}", '
                '(int)(strrchr(g_assets_dir, \'/\') - g_assets_dir), g_assets_dir);')
        if source.name == 'kl_jni_services.c':
            # Java prints a locale as en_US; the parts are the ones getLanguage and getCountry give.
            text = replace_once(text, '''// null means "this route is not presenting to a secondary display"''', '''static klj_val qxr_Locale_toString(void *env, void *self, const klj_val *a, int n) {
    (void)env; (void)self; (void)a; (void)n;
    char lang[16], country[16], name[40];
    klj_locale_parts(lang, sizeof lang, country, sizeof country);
    snprintf(name, sizeof name, *country ? "%s_%s" : "%s", lang, country);
    return (klj_val){.l = kl_jni_new_string(name)};
}

// null means "this route is not presenting to a secondary display"''')
            text = replace_once(text, '''    {"java/util/Locale", "toLanguageTag",''', '''    {"java/util/Locale", "toString", "()Ljava/lang/String;", qxr_Locale_toString},
    {"java/util/Locale", "toLanguageTag",''')
            # Called by reflection with a null folder type, the guest names Object throughout.
            text = replace_once(text, '''    {"android/content/Context", "getFilesDir",''', '''    {"android/content/Context", "getExternalFilesDir", "(Ljava/lang/Object;)Ljava/lang/Object;", klj_Context_getExternalFilesDir},
    {"android/content/Context", "getFilesDir",''')
            text = replace_once(text, '''    st->data = malloc((size_t)sz + 1);
    st->len  = fread(st->data, 1, (size_t)sz, f);
    st->data[st->len] = '\\0';
    fclose(f);''', '''    if (!st || sz < 0) { free(st); fclose(f); return (klj_val){.l = NULL}; }
    st->f = f;
    st->len = (size_t)sz;''')
    elif source.name == 'kl_jni_android.c':
        # The Android diagnostic constructor already reports that its watchdog
        # is unavailable. Stopping that inactive watchdog must also be served.
        text = replace_once(text, 'const klj_binding klj_bind_android[] = {', '''static klj_val qxr_BacktraceANRWatchdog_stop(void *env, void *self, const klj_val *a, int n) {
    (void)env; (void)self; (void)a; (void)n;
    return (klj_val){0};
}

const klj_binding klj_bind_android[] = {
    {"backtraceio/unity/BacktraceANRWatchdog", "stopMonitoring", "()V", qxr_BacktraceANRWatchdog_stop},''')
    elif source.name == 'kl_image.c':
        text = replace_once(text, '''    int fd = open(path, O_RDONLY);
    if (fd < 0) { err("open %s: %s", path, strerror(errno)); return NULL; }
    struct stat sb;
    if (fstat(fd, &sb) != 0) { err("fstat: %s", strerror(errno)); close(fd); return NULL; }
    if (sb.st_size < (off_t)sizeof(Elf64_Ehdr)) { err("truncated ELF header"); close(fd); return NULL; }
    uint8_t *file = mmap(NULL, (size_t)sb.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (file == MAP_FAILED) { err("mmap file: %s", strerror(errno)); return NULL; }''', '''    struct stat sb;
    uint8_t *file;
    if (qapk_library_path(path)) {
        size_t size;
        file = qapk_library_map(path, &size);
        if (file == MAP_FAILED) { err("APK library: %s", strerror(errno)); return NULL; }
        sb.st_size = (off_t)size;
        if (size < sizeof(Elf64_Ehdr)) { err("truncated ELF header"); munmap(file, size); return NULL; }
    } else {
        int fd = open(path, O_RDONLY);
        if (fd < 0) { err("open %s: %s", path, strerror(errno)); return NULL; }
        if (fstat(fd, &sb) != 0) { err("fstat: %s", strerror(errno)); close(fd); return NULL; }
        if (sb.st_size < (off_t)sizeof(Elf64_Ehdr)) { err("truncated ELF header"); close(fd); return NULL; }
        file = mmap(NULL, (size_t)sb.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
        close(fd);
        if (file == MAP_FAILED) { err("mmap file: %s", strerror(errno)); return NULL; }
    }''')
        text = replace_once(text, '''int kl_list_needed(const char *path, char names[][128], int max) {
    int fd = open(path, O_RDONLY);''', '''int kl_list_needed(const char *path, char names[][128], int max) {
    if (qapk_library_path(path)) {
        size_t size;
        uint8_t *file = qapk_library_map(path, &size);
        if (file == MAP_FAILED) return -1;
        int n = -1;
        if (size >= sizeof(Elf64_Ehdr)) {
            const Elf64_Ehdr *eh = (const Elf64_Ehdr *)file;
            if (!memcmp(eh->e_ident, "\\x7f" "ELF", 4) && eh->e_machine == 183)
                n = elf_list_needed(file, 0, names, max);
        }
        munmap(file, size);
        return n;
    }
    int fd = open(path, O_RDONLY);''')
    else:
        raise ValueError(f'Unknown APK overlay: {source}')
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_text(text)


if __name__ == '__main__':
    prepare(Path(sys.argv[1]), Path(sys.argv[2]))
