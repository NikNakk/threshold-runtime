// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
#include "apk_assets_redirect.h"
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void *parallel_read(void *p) {
  int fd = *(int *)p;
  for (int i = 0; i < 1000; i++) {
    char b[4] = {0};
    assert(pread(fd, b, 3, 4) == 3);
    assert(!memcmp(b, "456", 3));
  }
  return NULL;
}
int main(int argc, char **argv) {
  assert(argc == 3);
  assert(setenv("QXR_APK_LIBRARIES", "1", 1) == 0);
  if (!strcmp(argv[2], "bad")) {
    assert(qapk_mount(argv[1], "/virtual/assets") < 0);
    return 0;
  }
  assert(qapk_mount(argv[1], "/virtual/assets") == 0);
  if (!strcmp(argv[2], "aliases")) {
    const char *alias =
        "/virtual/data/sourcevr_runtime_data/v1/overlay/hl2/test.vpk";
    struct stat info;
    assert(stat(alias, &info) == 0 && info.st_size == 262400);
    FILE *file = fopen(alias, "rb");
    assert(file);
    unsigned char bytes[4];
    assert(fread(bytes, 1, 4, file) == 4);
    for (int i = 0; i < 4; i++)
      assert(bytes[i] == i);
    fclose(file);
    size_t size;
    void *library =
        qapk_library_map("/virtual/lib/arm64-v8a/libalias.so", &size);
    assert(library != MAP_FAILED && !memcmp(library,
                                            "\x7f"
                                            "ELF",
                                            4));
    munmap(library, size);
    return 0;
  }
  if (!strcmp(argv[2], "corrupt")) {
    assert(open("/virtual/assets/deflated", O_RDONLY) < 0);
    return 0;
  }
  const char *library = "/virtual/lib/arm64-v8a/libfixture.so";
  assert(qapk_library_path(library));
  size_t library_size = 0;
  char *saved_tmp = getenv("TMPDIR") ? strdup(getenv("TMPDIR")) : NULL;
  setenv("TMPDIR", "/no-temporary-files-allowed", 1);
  void *elf = qapk_library_map(library, &library_size);
  assert(elf != MAP_FAILED && library_size == 4 + 15 * 4096);
  assert(!memcmp(elf,
                 "\x7f"
                 "ELF",
                 4));
  assert(!memcmp((char *)elf + library_size - 15, "library payload", 15));
  munmap(elf, library_size);
  if (saved_tmp) {
    setenv("TMPDIR", saved_tmp, 1);
    free(saved_tmp);
  } else
    unsetenv("TMPDIR");
  struct stat st;
  assert(stat("/virtual/assets/dir/stored", &st) == 0 && st.st_size == 10);
  assert(stat("/virtual/assets", &st) == 0 && S_ISDIR(st.st_mode));
  assert(stat("/virtual/assets/emptydir", &st) == 0 && S_ISDIR(st.st_mode));
  assert(stat("/virtual/assets/../secret", &st) < 0);
  char alias[4096];
  snprintf(alias, sizeof alias, "%s/assets/dir/stored", argv[1]);
  int fd = open(alias, O_RDONLY);
  assert(fd >= 0);
  char b[128] = {0};
  assert(read(fd, b, 4) == 4 && !memcmp(b, "0123", 4));
  int copy = dup(fd);
  assert(copy >= 0);
  assert(read(copy, b, 2) == 2 && !memcmp(b, "45", 2));
  assert(lseek(fd, 0, SEEK_CUR) == 6);
  int copy2 = fcntl(fd, F_DUPFD_CLOEXEC, (uintptr_t)0);
  assert(copy2 >= 0);
  assert(read(copy2, b, 2) == 2 && !memcmp(b, "67", 2));
  assert(pread(fd, b, sizeof b, 8) == 2 && !memcmp(b, "89", 2));
  assert(lseek(fd, 0, SEEK_CUR) == 8);
  assert(lseek(fd, 5, SEEK_END) == 15 && read(fd, b, 1) == 0);
  assert(lseek(fd, -1, SEEK_SET) == -1);
  assert(fstat(fd, &st) == 0 && st.st_size == 10);
  int replaced = open("/dev/null", O_RDONLY);
  assert(dup2(fd, replaced) == replaced);
  assert(lseek(replaced, 0, SEEK_SET) == 0);
  assert(read(fd, b, 1) == 1 && b[0] == '0');
  close(replaced);
  close(copy);
  close(copy2);
  pthread_t workers[4];
  for (int i = 0; i < 4; i++)
    assert(!pthread_create(workers + i, NULL, parallel_read, &fd));
  for (int i = 0; i < 4; i++)
    pthread_join(workers[i], NULL);
  void *m = mmap(NULL, 10, PROT_READ, MAP_PRIVATE, fd, 0);
  assert(m != MAP_FAILED && !memcmp(m, "0123456789", 10));
  munmap(m, 10);
  close(fd);
  fd = open("/virtual/assets/empty-deflated", O_RDONLY);
  assert(fd >= 0 && read(fd, b, 1) == 0);
  close(fd);
  FILE *f = fopen("/virtual/assets/dir/stored", "rb");
  assert(f);
  assert(fileno(f) >= 0);
  assert(fseek(f, -2, SEEK_END) == 0);
  assert(fread(b, 1, 10, f) == 2 && !memcmp(b, "89", 2));
  assert(!fclose(f));
  fd = open("/virtual/assets/deflated", O_RDONLY);
  assert(fd >= 0);
  assert(fstat(fd, &st) == 0 && st.st_size == 262400);
  assert(pread(fd, b, 128, 262272) == 128);
  for (int i = 0; i < 128; i++)
    assert((unsigned char)b[i] == (unsigned char)(128 + i));
  close(fd);
  const char *boundaries[] = {"/virtual/assets/chunk-boundary",
                              "/virtual/assets/full-output-boundary"};
  for (unsigned i = 0; i < 2; i++) {
    fd = open(boundaries[i], O_RDONLY);
    assert(fd >= 0);
    size_t total = 0;
    ssize_t got;
    while ((got = read(fd, b, sizeof b)) > 0)
      total += (size_t)got;
    assert(got == 0 && total == 262144);
    close(fd);
  }
  fd = open("/virtual/assets/empty", O_RDONLY);
  assert(fd >= 0 && read(fd, b, 1) == 0);
  close(fd);
  assert(open("/virtual/assets/dir/stored", O_WRONLY) < 0 && errno == EROFS);
  assert(open("/virtual/assets/new", O_CREAT | O_WRONLY, 0600) < 0 &&
         errno == EROFS);
  assert(unlink("/virtual/assets/dir/stored") < 0 && errno == EROFS);
  assert(rename("/virtual/assets/dir/stored", "/tmp/nope") < 0 &&
         errno == EROFS);
  assert(access("/virtual/assets/dir/stored", W_OK) < 0);
  DIR *d = opendir("/virtual/assets/.");
  assert(d);
  int found = 0;
  struct dirent *e;
  while ((e = readdir(d)))
    if (!strcmp(e->d_name, "dir")) {
      assert(e->d_type == DT_DIR);
      found = 1;
    }
  assert(found);
  closedir(d);
  int64_t start = -1, len = -1;
  fd = qapk_asset_fd("/virtual/assets/dir/stored", &start, &len);
  assert(fd >= 0 && start > 0 && len == 10);
  assert(pread(fd, b, 10, start) == 10 && !memcmp(b, "0123456789", 10));
  close(fd);
  start = -1;
  len = -1;
  assert(qapk_asset_fd("/virtual/assets/deflated", &start, &len) < 0 &&
         start == -1 && len == -1);
  void *base = NULL;
  size_t size = 0;
  void *data = qapk_asset_buffer("/virtual/assets/dir/stored", &base, &size);
  assert(data && base && size >= 10 && !memcmp(data, "0123456789", 10));
  munmap(base, size);
  // A real host pipe must retain host behavior alongside the virtual files.
  int pipefd[2];
  assert(!pipe(pipefd));
  assert(write(pipefd[1], "ok", 2) == 2);
  assert(read(pipefd[0], b, 2) == 2 && !memcmp(b, "ok", 2));
  close(pipefd[0]);
  close(pipefd[1]);
  puts("PASS: APK windows, streams, directories, native descriptors, mappings "
       "and write rejection");
  return 0;
}
