// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
// Experimental read-only APK mount. No Klepton dependencies: also
// fixture-tested.
#include "apk_assets.h"
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

typedef struct {
  char *name;
  uint64_t base, size, packed;
  uint32_t crc;
  int method;
  int directory;
} entry;
typedef struct descriptor {
  int fd;
  entry *e;
  uint64_t base;
  struct descriptor *next;
} descriptor;
typedef struct directory {
  struct directory *next;
  size_t pos, count;
  struct dirent *items;
} directory;
static entry *entries;
static size_t count;
static char *archive_path, *archive_alias, *asset_root, *library_root,
    *data_root;
static int library_mode;
static descriptor *fds;
static directory *dirs;
typedef struct stream {
  int fd;
  FILE *file;
  struct stream *next;
} stream;
static stream *streams;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static uint16_t u16(const unsigned char *p) {
  return p[0] | (uint16_t)p[1] << 8;
}
static uint32_t u32(const unsigned char *p) {
  return u16(p) | (uint32_t)u16(p + 2) << 16;
}
static int exact(int fd, void *p, size_t n, uint64_t off) {
  return pread(fd, p, n, (off_t)off) == (ssize_t)n ? 0 : -1;
}
static int safe(const char *p) {
  if (*p == '/' || strchr(p, '\\'))
    return 0;
  for (const char *s = p; *s;) {
    const char *e = strchr(s, '/');
    size_t n = e ? (size_t)(e - s) : strlen(s);
    if (!n || (n == 1 && *s == '.') || (n == 2 && s[0] == '.' && s[1] == '.'))
      return 0;
    if (!e)
      break;
    s = e + 1;
  }
  return 1;
}
// Map both host paths and APK pseudo-paths to archive-relative names.
static const char *raw_relative(const char *path) {
  if (!archive_path || !path)
    return NULL;
  static _Thread_local char mapped[PATH_MAX];
  const char *roots[] = {asset_root, library_mode ? library_root : NULL,
                         data_root};
  const char *names[] = {"assets", "lib/arm64-v8a",
                         "data/sourcevr_runtime_data"};
  for (size_t i = 0; i < 3; i++) {
    if (!roots[i])
      continue;
    size_t n = strlen(roots[i]);
    if (!strncmp(path, roots[i], n) && (!path[n] || path[n] == '/')) {
      if (snprintf(mapped, sizeof mapped, "%s%s", names[i], path + n) >=
          (int)sizeof mapped)
        return "..";
      return mapped;
    }
  }
  const char *prefixes[] = {archive_path, archive_alias};
  for (size_t i = 0; i < 2; i++) {
    size_t n = strlen(prefixes[i]);
    if (strncmp(path, prefixes[i], n) || path[n] != '/')
      continue;
    const char *suffix = path + n + 1;
    if ((!strncmp(suffix, "assets", 6) && (!suffix[6] || suffix[6] == '/')) ||
        (library_mode && !strncmp(suffix, "lib/arm64-v8a", 13) &&
         (!suffix[13] || suffix[13] == '/')))
      return suffix;
  }
  return NULL;
}
static const char *relative(const char *path) {
  const char *raw = raw_relative(path);
  if (!raw)
    return NULL;
  static _Thread_local char normalized[PATH_MAX];
  size_t used = 0;
  for (const char *p = raw; *p;) {
    while (*p == '/')
      p++;
    if (!*p)
      break;
    const char *end = strchr(p, '/');
    size_t n = end ? (size_t)(end - p) : strlen(p);
    if (n == 1 && *p == '.') {
      p += n;
      continue;
    }
    if (n == 2 && p[0] == '.' && p[1] == '.')
      return "..";
    if (used + n + 2 > sizeof normalized)
      return "..";
    if (used)
      normalized[used++] = '/';
    memcpy(normalized + used, p, n);
    used += n;
    p += n;
  }
  normalized[used] = 0;
  return normalized;
}
static entry *find(const char *name) {
  for (size_t i = 0; i < count; i++)
    if (!strcmp(entries[i].name, name))
      return entries + i;
  return NULL;
}
// Sidecar aliases preserve SourceVR's hashed APK storage without extracting it.
static int load_aliases(const char *root) {
  char path[PATH_MAX];
  const char *override = getenv("QXR_APK_ALIASES");
  if (override) {
    if (snprintf(path, sizeof path, "%s", override) >= (int)sizeof path)
      return -1;
  } else {
    if (snprintf(path, sizeof path, "%s/../apk-aliases.tsv", root) >=
        (int)sizeof path)
      return -1;
  }
  FILE *f = fopen(path, "r");
  if (!f)
    return !override && errno == ENOENT ? 0 : -1;
  char line[8192];
  int result = -1;
  if (!fgets(line, sizeof line, f) ||
      strcmp(line, "threshold-runtime/apk-aliases-1\n"))
    goto done;
  while (fgets(line, sizeof line, f)) {
    size_t n = strlen(line);
    if (!n || line[n - 1] != '\n')
      goto done;
    line[--n] = 0;
    char *tab = strchr(line, '\t');
    if (!tab || strchr(tab + 1, '\t'))
      goto done;
    *tab++ = 0;
    if (!safe(line) || !safe(tab) ||
        (strncmp(line, "data/sourcevr_runtime_data/", 27) &&
         (!library_mode || strncmp(line, "lib/arm64-v8a/", 14))))
      goto done;
    entry *source = find(tab);
    if (!source || source->directory)
      goto done;
    entry *existing = find(line);
    if (existing) {
      // SourceVR repeats its identical libc++ binary in the native graph.
      if (existing->directory || existing->size != source->size ||
          existing->crc != source->crc)
        goto done;
      continue;
    }
    entry alias = *source;
    alias.name = strdup(line);
    if (!alias.name)
      goto done;
    if (count >= 65535) {
      free(alias.name);
      goto done;
    }
    entry *grown = realloc(entries, (count + 1) * sizeof *entries);
    if (!grown) {
      free(alias.name);
      goto done;
    }
    entries = grown;
    entries[count++] = alias;
  }
  if (ferror(f))
    goto done;
  result = 0;
done:
  fclose(f);
  return result;
}
static int isdir(const char *name) {
  entry *exact_entry = find(name);
  if (exact_entry && exact_entry->directory)
    return 1;
  if (!*name)
    return 1;
  size_t n = strlen(name);
  for (size_t i = 0; i < count; i++)
    if (!strncmp(entries[i].name, name, n) && entries[i].name[n] == '/')
      return 1;
  return 0;
}
static descriptor *lookup(int fd) {
  for (descriptor *d = fds; d; d = d->next)
    if (d->fd == fd)
      return d;
  return NULL;
}
static int track(int fd, entry *e, uint64_t base) {
  descriptor *d = malloc(sizeof *d);
  if (!d) {
    close(fd);
    errno = ENOMEM;
    return -1;
  }
  *d = (descriptor){fd, e, base, fds};
  fds = d;
  return fd;
}
static void forget(int fd) {
  descriptor **p = &fds;
  while (*p) {
    if ((*p)->fd == fd) {
      descriptor *d = *p;
      *p = d->next;
      free(d);
      return;
    }
    p = &(*p)->next;
  }
}

int qapk_mount(const char *apk, const char *root) {
  if (archive_path) {
    errno = EBUSY;
    return -1;
  }
  const char *mode = getenv("QXR_APK_LIBRARIES");
  library_mode = mode && !strcmp(mode, "1");
  int fd = open(apk, O_RDONLY | O_CLOEXEC);
  struct stat st;
  if (fd < 0)
    return -1;
  if (fstat(fd, &st) || st.st_size < 22) {
    close(fd);
    errno = EINVAL;
    return -1;
  }
  uint64_t size = (uint64_t)st.st_size;
  size_t tail = size < 65557 ? (size_t)size : 65557;
  unsigned char *buf = malloc(tail);
  if (!buf) {
    close(fd);
    return -1;
  }
  if (exact(fd, buf, tail, size - tail))
    goto bad;
  ssize_t end = -1;
  for (ssize_t i = (ssize_t)tail - 22; i >= 0; i--)
    if (u32(buf + i) == 0x06054b50 &&
        (size_t)i + 22 + u16(buf + i + 20) == tail) {
      end = i;
      break;
    }
  if (end < 0)
    goto bad;
  unsigned char *h = buf + end;
  uint32_t n = u16(h + 10), cdsize = u32(h + 12), cdoff = u32(h + 16);
  if (u16(h + 4) || u16(h + 6) || u16(h + 8) != n || n == 65535 ||
      cdsize == UINT32_MAX || cdoff == UINT32_MAX ||
      (uint64_t)cdoff + cdsize > size - tail + (uint64_t)end)
    goto bad;
  // Bound metadata allocation even for an adversarial central directory.
  if (cdsize > 64 * 1024 * 1024)
    goto bad;
  free(buf);
  buf = malloc(cdsize ? cdsize : 1);
  if (!buf) {
    close(fd);
    return -1;
  }
  if (exact(fd, buf, cdsize, cdoff))
    goto bad;
  entries = calloc(n ? n : 1, sizeof *entries);
  if (!entries)
    goto bad;
  size_t p = 0;
  for (uint32_t i = 0; i < n; i++) {
    if (p + 46 > cdsize || u32(buf + p) != 0x02014b50)
      goto bad;
    h = buf + p;
    size_t nl = u16(h + 28), extra = u16(h + 30), comment = u16(h + 32);
    if (p + 46 + nl + extra + comment > cdsize || memchr(h + 46, 0, nl))
      goto bad;
    if ((nl > 7 && !memcmp(h + 46, "assets/", 7)) ||
        (library_mode && nl > 14 && !memcmp(h + 46, "lib/arm64-v8a/", 14))) {
      entry e = {0};
      e.directory = h[46 + nl - 1] == '/';
      e.name = strndup((char *)h + 46, nl - (size_t)e.directory);
      if (!e.name)
        goto bad;
      e.method = u16(h + 10);
      e.packed = u32(h + 20);
      e.size = u32(h + 24);
      e.crc = u32(h + 16);
      uint64_t local = u32(h + 42);
      unsigned char lh[30];
      if (!safe(e.name) || find(e.name) || u16(h + 8) & 1 ||
          (e.method != 0 && e.method != 8) || e.size == UINT32_MAX ||
          e.packed == UINT32_MAX || local == UINT32_MAX ||
          exact(fd, lh, 30, local) || u32(lh) != 0x04034b50 ||
          u16(lh + 8) != e.method || u16(lh + 6) & 1) {
        free(e.name);
        goto bad;
      }
      e.base = local + 30 + u16(lh + 26) + u16(lh + 28);
      if (e.base + e.packed > cdoff || (e.method == 0 && e.packed != e.size)) {
        free(e.name);
        goto bad;
      }
      entries[count++] = e;
    }
    p += 46 + nl + extra + comment;
  }
  if (p != cdsize)
    goto bad;
  archive_path = realpath(apk, NULL);
  archive_alias = strdup(apk);
  asset_root = strdup(root);
  library_root = malloc(strlen(root) + 20);
  if (library_root) {
    strcpy(library_root, root);
    char *slash = strrchr(library_root, '/');
    if (!slash || strcmp(slash, "/assets")) {
      free(library_root);
      library_root = NULL;
    } else
      strcpy(slash, "/lib/arm64-v8a");
  }
  data_root = malloc(strlen(root) + 40);
  if (data_root) {
    strcpy(data_root, root);
    char *slash = strrchr(data_root, '/');
    if (!slash) {
      free(data_root);
      data_root = NULL;
    } else
      strcpy(slash, "/data/sourcevr_runtime_data");
  }
  if (!archive_path || !archive_alias || !asset_root || !library_root ||
      !data_root || load_aliases(root))
    goto bad;
  free(buf);
  close(fd);
  fprintf(stderr, "[apk-assets] mounted %zu assets read-only from %s\n", count,
          archive_path);
  return 0;
bad:
  free(buf);
  close(fd);
  for (size_t i = 0; i < count; i++)
    free(entries[i].name);
  free(entries);
  entries = NULL;
  count = 0;
  free(archive_path);
  archive_path = NULL;
  free(archive_alias);
  archive_alias = NULL;
  free(asset_root);
  asset_root = NULL;
  free(library_root);
  library_root = NULL;
  free(data_root);
  data_root = NULL;
  errno = EINVAL;
  return -1;
}

// Decode with CRC and size validation into either memory or an unlinked file.
static int unpack(entry *e, int out, unsigned char *memory) {
  int in = open(archive_path, O_RDONLY | O_CLOEXEC), result = -1;
  uint64_t pos = 0, total = 0;
  unsigned char input[65536], output[65536];
  z_stream zs = {0};
  int zready = 0, done = 0;
  uLong crc = crc32(0, NULL, 0);
  if (in < 0)
    goto finish;
  if (e->method == 8) {
    if (inflateInit2(&zs, -MAX_WBITS) != Z_OK)
      goto finish;
    zready = 1;
  }
  while (pos < e->packed || (zready && !done)) {
    if (!zready || !zs.avail_in) {
      size_t n = e->packed - pos > sizeof input ? sizeof input
                                                : (size_t)(e->packed - pos);
      if (n && exact(in, input, n, e->base + pos))
        goto finish;
      pos += n;
      if (!zready) {
        if (memory)
          memcpy(memory + total, input, n);
        else if (write(out, input, n) != (ssize_t)n)
          goto finish;
        crc = crc32(crc, input, (uInt)n);
        total += n;
        continue;
      }
      zs.next_in = input;
      zs.avail_in = (uInt)n;
    }
    uInt before = zs.avail_in;
    zs.next_out = output;
    zs.avail_out = sizeof output;
    int rc = inflate(&zs, Z_NO_FLUSH);
    size_t got = sizeof output - zs.avail_out;
    if (total + got > e->size)
      goto finish;
    if (memory)
      memcpy(memory + total, output, got);
    else if (got && write(out, output, got) != (ssize_t)got)
      goto finish;
    crc = crc32(crc, output, (uInt)got);
    total += got;
    if (rc == Z_STREAM_END) {
      done = 1;
      if (zs.avail_in || pos != e->packed)
        goto finish;
    } else if (rc != Z_OK ||
               (!got && before == zs.avail_in && pos == e->packed)) {
      goto finish;
    }
  }
  if ((zready && !done) || total != e->size || crc != e->crc) {
    errno = EIO;
    goto finish;
  }
  result = 0;
finish:
  if (zready)
    inflateEnd(&zs);
  if (in >= 0)
    close(in);
  if (result < 0)
    errno = EIO;
  return result;
}
// File-backed fallback for ordinary file APIs and guest mmap.
static int materialize(entry *e) {
  const char *tmp = getenv("TMPDIR");
  if (!tmp)
    tmp = "/tmp";
  char path[PATH_MAX];
  if (snprintf(path, sizeof path, "%s/qapk-XXXXXX", tmp) >= (int)sizeof path) {
    errno = ENAMETOOLONG;
    return -1;
  }
  int out = mkstemp(path);
  if (out < 0)
    return -1;
  int result = -1;
  if (!unpack(e, out, NULL))
    result = open(path, O_RDONLY | O_CLOEXEC);
  close(out);
  unlink(path);
  if (result >= 0)
    fprintf(stderr, "[apk-assets] materialized %llu bytes: %s\n",
            (unsigned long long)e->size, e->name);
  return result;
}
int qapk_open(const char *path, int flags, ...) {
  mode_t mode = 0;
  if (flags & O_CREAT) {
    va_list ap;
    va_start(ap, flags);
    mode = (mode_t)va_arg(ap, int);
    va_end(ap);
  }
  const char *r = relative(path);
  if (!r)
    return open(path, flags, mode);
  if ((flags & O_ACCMODE) != O_RDONLY ||
      flags & (O_CREAT | O_TRUNC | O_APPEND)) {
    errno = EROFS;
    return -1;
  }
  if (!safe(r) && *r) {
    errno = EACCES;
    return -1;
  }
  entry *e = find(r);
  if (!e) {
    errno = isdir(r) ? EISDIR : ENOENT;
    return -1;
  }
  if (e->directory) {
    errno = EISDIR;
    return -1;
  }
  if (flags & O_DIRECTORY) {
    errno = ENOTDIR;
    return -1;
  }
  int fd =
      e->method ? materialize(e) : open(archive_path, O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    return -1;
  uint64_t base = e->method ? 0 : e->base;
  if (lseek(fd, (off_t)base, SEEK_SET) < 0) {
    close(fd);
    return -1;
  }
  pthread_mutex_lock(&lock);
  fd = track(fd, e, base);
  pthread_mutex_unlock(&lock);
  return fd;
}
int qapk_openat(int dir, const char *path, int flags, ...) {
  mode_t mode = 0;
  if (flags & O_CREAT) {
    va_list ap;
    va_start(ap, flags);
    mode = (mode_t)va_arg(ap, int);
    va_end(ap);
  }
  if (path[0] == '/' || dir == AT_FDCWD)
    return qapk_open(path, flags, mode);
  return openat(dir, path, flags, mode);
}
int qapk_stat(const char *path, struct stat *st) {
  const char *r = relative(path);
  if (!r)
    return stat(path, st);
  if (*r && !safe(r)) {
    errno = EACCES;
    return -1;
  }
  entry *e = find(r);
  int directory = isdir(r);
  if (!e && !directory) {
    errno = ENOENT;
    return -1;
  }
  memset(st, 0, sizeof *st);
  st->st_mode = e && !e->directory ? (S_IFREG | 0444) : (S_IFDIR | 0555);
  st->st_nlink = 1;
  st->st_size = e ? (off_t)e->size : 0;
  return 0;
}
int qapk_lstat(const char *p, struct stat *s) {
  return relative(p) ? qapk_stat(p, s) : lstat(p, s);
}
int qapk_access(const char *p, int mode) {
  if (!relative(p))
    return access(p, mode);
  struct stat s;
  if (qapk_stat(p, &s))
    return -1;
  if (mode & W_OK) {
    errno = EROFS;
    return -1;
  }
  if ((mode & X_OK) && !S_ISDIR(s.st_mode)) {
    errno = EACCES;
    return -1;
  }
  return 0;
}
int qapk_fstat(int fd, struct stat *st) {
  pthread_mutex_lock(&lock);
  descriptor *d = lookup(fd);
  int r = fstat(fd, st);
  if (d && !r) {
    st->st_size = (off_t)d->e->size;
    st->st_mode = S_IFREG | 0444;
  }
  pthread_mutex_unlock(&lock);
  return r;
}
ssize_t qapk_pread(int fd, void *buf, size_t n, off_t off) {
  pthread_mutex_lock(&lock);
  descriptor *d = lookup(fd);
  ssize_t r;
  if (!d) {
    pthread_mutex_unlock(&lock);
    return pread(fd, buf, n, off);
  } else if (off < 0) {
    errno = EINVAL;
    r = -1;
  } else if ((uint64_t)off >= d->e->size)
    r = 0;
  else {
    uint64_t rem = d->e->size - (uint64_t)off;
    if (n > rem)
      n = (size_t)rem;
    r = pread(fd, buf, n, (off_t)d->base + off);
  }
  pthread_mutex_unlock(&lock);
  return r;
}
ssize_t qapk_read(int fd, void *buf, size_t n) {
  pthread_mutex_lock(&lock);
  descriptor *d = lookup(fd);
  ssize_t r;
  if (!d) {
    pthread_mutex_unlock(&lock);
    return read(fd, buf, n);
  } else {
    off_t pos = lseek(fd, 0, SEEK_CUR) - (off_t)d->base;
    if (pos < 0) {
      errno = EINVAL;
      r = -1;
    } else if ((uint64_t)pos >= d->e->size)
      r = 0;
    else {
      uint64_t rem = d->e->size - (uint64_t)pos;
      if (n > rem)
        n = (size_t)rem;
      r = read(fd, buf, n);
    }
  }
  pthread_mutex_unlock(&lock);
  return r;
}
ssize_t qapk_readv(int fd, const struct iovec *v, int n) {
  if (n < 0 || n > IOV_MAX) {
    errno = EINVAL;
    return -1;
  }
  pthread_mutex_lock(&lock);
  descriptor *d = lookup(fd);
  if (!d) {
    pthread_mutex_unlock(&lock);
    return readv(fd, v, n);
  }
  off_t pos = lseek(fd, 0, SEEK_CUR) - (off_t)d->base;
  if (pos < 0) {
    pthread_mutex_unlock(&lock);
    errno = EINVAL;
    return -1;
  }
  uint64_t remaining =
      (uint64_t)pos < d->e->size ? d->e->size - (uint64_t)pos : 0;
  struct iovec *window = calloc(n ? (size_t)n : 1, sizeof *window);
  if (!window) {
    pthread_mutex_unlock(&lock);
    return -1;
  }
  for (int i = 0; i < n; i++) {
    window[i] = v[i];
    if (window[i].iov_len > remaining)
      window[i].iov_len = (size_t)remaining;
    remaining -= window[i].iov_len;
  }
  ssize_t result = readv(fd, window, n);
  free(window);
  pthread_mutex_unlock(&lock);
  return result;
}
off_t qapk_lseek(int fd, off_t off, int whence) {
  pthread_mutex_lock(&lock);
  descriptor *d = lookup(fd);
  off_t r;
  if (!d)
    r = lseek(fd, off, whence);
  else {
    off_t pos = whence == SEEK_SET   ? 0
                : whence == SEEK_CUR ? lseek(fd, 0, SEEK_CUR) - (off_t)d->base
                : whence == SEEK_END ? (off_t)d->e->size
                                     : -1;
    off_t target;
    if (pos < 0 || __builtin_add_overflow(pos, off, &target) || target < 0 ||
        target > LLONG_MAX - (off_t)d->base) {
      errno = EINVAL;
      r = -1;
    } else {
      r = lseek(fd, (off_t)d->base + target, SEEK_SET);
      if (r >= 0)
        r -= (off_t)d->base;
    }
  }
  pthread_mutex_unlock(&lock);
  return r;
}
int qapk_close(int fd) {
  pthread_mutex_lock(&lock);
  forget(fd);
  int r = close(fd);
  pthread_mutex_unlock(&lock);
  return r;
}
int qapk_dup(int fd) {
  pthread_mutex_lock(&lock);
  descriptor *d = lookup(fd);
  int r = dup(fd);
  if (r >= 0 && d)
    r = track(r, d->e, d->base);
  pthread_mutex_unlock(&lock);
  return r;
}
int qapk_dup2(int from, int to) {
  pthread_mutex_lock(&lock);
  descriptor *d = lookup(from);
  entry *e = d ? d->e : NULL;
  uint64_t base = d ? d->base : 0;
  int r = dup2(from, to);
  if (r >= 0 && from != to) {
    forget(to);
    if (e)
      r = track(r, e, base);
  }
  pthread_mutex_unlock(&lock);
  return r;
}
int qapk_fcntl(int fd, int cmd, ...) {
  uintptr_t arg = 0;
  if (cmd != F_GETFD && cmd != F_GETFL && cmd != F_GETOWN) {
    va_list ap;
    va_start(ap, cmd);
    if (cmd == F_DUPFD || cmd == F_DUPFD_CLOEXEC || cmd == F_SETFD ||
        cmd == F_SETFL || cmd == F_SETOWN)
      arg = (uintptr_t)va_arg(ap, int);
    else
      arg = va_arg(ap, uintptr_t);
    va_end(ap);
  }
  pthread_mutex_lock(&lock);
  descriptor *d = lookup(fd);
  if (!d) {
    pthread_mutex_unlock(&lock);
    return fcntl(fd, cmd, arg);
  }
  int r = fcntl(fd, cmd, arg);
  if (r >= 0 && d && (cmd == F_DUPFD || cmd == F_DUPFD_CLOEXEC))
    r = track(r, d->e, d->base);
  pthread_mutex_unlock(&lock);
  return r;
}
static int stream_read(void *p, char *b, int n) {
  return (int)qapk_read(((stream *)p)->fd, b, (size_t)n);
}
static fpos_t stream_seek(void *p, fpos_t off, int whence) {
  return qapk_lseek(((stream *)p)->fd, off, whence);
}
static int stream_close(void *p) {
  stream *s = p;
  pthread_mutex_lock(&lock);
  stream **link = &streams;
  while (*link && *link != s)
    link = &(*link)->next;
  if (*link)
    *link = s->next;
  pthread_mutex_unlock(&lock);
  int r = qapk_close(s->fd);
  free(p);
  return r;
}
FILE *qapk_fdopen(int fd, const char *mode) {
  pthread_mutex_lock(&lock);
  int ours = lookup(fd) != NULL;
  pthread_mutex_unlock(&lock);
  if (!ours)
    return fdopen(fd, mode);
  if (strcmp(mode, "r") && strcmp(mode, "rb")) {
    errno = EROFS;
    return NULL;
  }
  stream *cookie = calloc(1, sizeof *cookie);
  if (!cookie)
    return NULL;
  cookie->fd = fd;
  FILE *f = funopen(cookie, stream_read, NULL, stream_seek, stream_close);
  if (!f)
    free(cookie);
  else {
    cookie->file = f;
    pthread_mutex_lock(&lock);
    cookie->next = streams;
    streams = cookie;
    pthread_mutex_unlock(&lock);
  }
  return f;
}
int qapk_fileno(FILE *file) {
  pthread_mutex_lock(&lock);
  for (stream *s = streams; s; s = s->next) {
    if (s->file == file) {
      int fd = s->fd;
      pthread_mutex_unlock(&lock);
      return fd;
    }
  }
  pthread_mutex_unlock(&lock);
  return fileno(file);
}
FILE *qapk_fopen(const char *path, const char *mode) {
  if (!relative(path))
    return fopen(path, mode);
  if (strcmp(mode, "r") && strcmp(mode, "rb")) {
    errno = EROFS;
    return NULL;
  }
  int fd = qapk_open(path, O_RDONLY);
  if (fd < 0)
    return NULL;
  FILE *f = qapk_fdopen(fd, mode);
  if (!f)
    qapk_close(fd);
  return f;
}
DIR *qapk_opendir(const char *path) {
  const char *r = relative(path);
  if (!r)
    return opendir(path);
  struct stat st;
  if (qapk_stat(path, &st))
    return NULL;
  if (!S_ISDIR(st.st_mode)) {
    errno = ENOTDIR;
    return NULL;
  }
  directory *d = calloc(1, sizeof *d);
  if (!d)
    return NULL;
  d->items = calloc(count ? count : 1, sizeof *d->items);
  if (!d->items) {
    free(d);
    return NULL;
  }
  size_t prefix = strlen(r);
  for (size_t i = 0; i < count; i++) {
    const char *s = entries[i].name;
    if (prefix) {
      if (strncmp(s, r, prefix) || s[prefix] != '/')
        continue;
      s += prefix + 1;
    }
    const char *slash = strchr(s, '/');
    size_t n = slash ? (size_t)(slash - s) : strlen(s);
    if (n >= sizeof d->items[0].d_name)
      continue;
    int seen = 0;
    for (size_t j = 0; j < d->count; j++)
      if (strlen(d->items[j].d_name) == n &&
          !memcmp(d->items[j].d_name, s, n)) {
        seen = 1;
        break;
      }
    if (seen)
      continue;
    struct dirent *v = d->items + d->count++;
    memcpy(v->d_name, s, n);
    v->d_name[n] = 0;
    v->d_namlen = (uint16_t)n;
    v->d_type = slash || entries[i].directory ? DT_DIR : DT_REG;
    v->d_ino = i + 1;
    v->d_reclen = sizeof *v;
  }
  pthread_mutex_lock(&lock);
  d->next = dirs;
  dirs = d;
  pthread_mutex_unlock(&lock);
  return (DIR *)d;
}
struct dirent *qapk_readdir(DIR *h) {
  pthread_mutex_lock(&lock);
  for (directory *d = dirs; d; d = d->next)
    if ((DIR *)d == h) {
      struct dirent *r = d->pos < d->count ? d->items + d->pos++ : NULL;
      pthread_mutex_unlock(&lock);
      return r;
    }
  pthread_mutex_unlock(&lock);
  return readdir(h);
}
int qapk_closedir(DIR *h) {
  pthread_mutex_lock(&lock);
  directory **p = &dirs;
  while (*p) {
    directory *d = *p;
    if ((DIR *)d == h) {
      *p = d->next;
      free(d->items);
      free(d);
      pthread_mutex_unlock(&lock);
      return 0;
    }
    p = &d->next;
  }
  pthread_mutex_unlock(&lock);
  return closedir(h);
}
void *qapk_mmap(void *addr, size_t len, int prot, int flags, int fd,
                off_t off) {
  if (flags & MAP_ANON)
    return mmap(addr, len, prot, flags, fd, off);
  pthread_mutex_lock(&lock);
  descriptor *d = lookup(fd);
  entry *e = d ? d->e : NULL;
  pthread_mutex_unlock(&lock);
  if (!e)
    return mmap(addr, len, prot, flags, fd, off);
  if (off < 0 || (uint64_t)off > e->size ||
      ((prot & PROT_WRITE) && !(flags & MAP_PRIVATE))) {
    errno = EINVAL;
    return MAP_FAILED;
  }
  int tmp = materialize(e);
  if (tmp < 0)
    return MAP_FAILED;
  void *p = mmap(addr, len, prot, flags, tmp, off);
  close(tmp);
  return p;
}
int qapk_asset_fd(const char *path, int64_t *off, int64_t *len) {
  const char *r = relative(path);
  entry *e = r ? find(r) : NULL;
  if (!e || e->method || e->directory) {
    errno = ENOTSUP;
    return -1;
  }
  int fd = open(archive_path, O_RDONLY | O_CLOEXEC);
  if (fd >= 0) {
    if (off)
      *off = (int64_t)e->base;
    if (len)
      *len = (int64_t)e->size;
  }
  return fd;
}
int qapk_unlink(const char *path) {
  if (relative(path)) {
    errno = EROFS;
    return -1;
  }
  return unlink(path);
}
int qapk_rename(const char *from, const char *to) {
  if (relative(from) || relative(to)) {
    errno = EROFS;
    return -1;
  }
  return rename(from, to);
}
int qapk_contains_path(const char *path) { return relative(path) != NULL; }
void *qapk_asset_buffer(const char *path, void **mapping,
                        size_t *mapping_size) {
  int64_t offset, length;
  int fd = qapk_asset_fd(path, &offset, &length);
  if (fd < 0)
    return NULL;
  if (!length) {
    close(fd);
    return NULL;
  }
  size_t page = (size_t)sysconf(_SC_PAGESIZE), delta = (size_t)offset % page;
  size_t size;
  if (__builtin_add_overflow((size_t)length, delta, &size)) {
    close(fd);
    errno = EOVERFLOW;
    return NULL;
  }
  void *base = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd,
                    (off_t)offset - (off_t)delta);
  close(fd);
  if (base == MAP_FAILED)
    return NULL;
  *mapping = base;
  *mapping_size = size;
  return (char *)base + delta;
}

int qapk_library_path(const char *path) {
  const char *r = relative(path);
  return library_mode && r && !strncmp(r, "lib/arm64-v8a/", 14);
}
void *qapk_library_map(const char *path, size_t *size) {
  const char *r = relative(path);
  entry *e = r ? find(r) : NULL;
  if (!qapk_library_path(path) || !e || e->directory) {
    errno = ENOENT;
    return MAP_FAILED;
  }
  if (!e->size) {
    errno = EINVAL;
    return MAP_FAILED;
  }
  void *memory = mmap(NULL, (size_t)e->size, PROT_READ | PROT_WRITE,
                      MAP_ANON | MAP_PRIVATE, -1, 0);
  if (memory == MAP_FAILED)
    return MAP_FAILED;
  if (unpack(e, -1, memory) || mprotect(memory, (size_t)e->size, PROT_READ)) {
    int error = errno;
    munmap(memory, (size_t)e->size);
    errno = error;
    return MAP_FAILED;
  }
  *size = (size_t)e->size;
  fprintf(stderr, "[apk-libraries] decoded to memory %llu bytes: %s\n",
          (unsigned long long)e->size, e->name);
  return memory;
}
