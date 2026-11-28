// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
#pragma once
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <unistd.h>

int qapk_mount(const char *apk, const char *assets);
int qapk_open(const char *, int, ...);
int qapk_openat(int, const char *, int, ...);
int qapk_stat(const char *, struct stat *);
int qapk_lstat(const char *, struct stat *);
int qapk_fstat(int, struct stat *);
int qapk_access(const char *, int);
ssize_t qapk_read(int, void *, size_t);
ssize_t qapk_pread(int, void *, size_t, off_t);
ssize_t qapk_readv(int, const struct iovec *, int);
off_t qapk_lseek(int, off_t, int);
int qapk_close(int);
int qapk_dup(int);
int qapk_dup2(int, int);
int qapk_fcntl(int, int, ...);
FILE *qapk_fopen(const char *, const char *);
FILE *qapk_fdopen(int, const char *);
int qapk_fileno(FILE *);
DIR *qapk_opendir(const char *);
struct dirent *qapk_readdir(DIR *);
int qapk_closedir(DIR *);
void *qapk_mmap(void *, size_t, int, int, int, off_t);
int qapk_unlink(const char *);
int qapk_rename(const char *, const char *);
// Android's native asset API: real APK descriptor + byte range, stored only.
int qapk_asset_fd(const char *path, int64_t *offset, int64_t *length);
int qapk_contains_path(const char *path);
void *qapk_asset_buffer(const char *path, void **mapping, size_t *mapping_size);
int qapk_library_path(const char *path);
// Read-only anonymous ELF input; release with munmap(pointer, *size).
void *qapk_library_map(const char *path, size_t *size);
