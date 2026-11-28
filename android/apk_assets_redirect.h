// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
// Build-time adapters for Klepton's host IO, including JNI/NDK host calls.
// Include system declarations before remapping identifiers. stat/lstat must be
// function-like macros so struct stat remains the host's ABI.
#pragma once
#include "apk_assets.h"
#define open qapk_open
#define openat qapk_openat
#define stat(...) qapk_stat(__VA_ARGS__)
#define lstat(...) qapk_lstat(__VA_ARGS__)
#define fstat qapk_fstat
#define access qapk_access
#define read qapk_read
#define pread qapk_pread
#define readv qapk_readv
#define lseek qapk_lseek
#define close qapk_close
#define dup qapk_dup
#define dup2 qapk_dup2
#define fcntl qapk_fcntl
#define fopen qapk_fopen
#define fdopen qapk_fdopen
#define fileno qapk_fileno
#define opendir qapk_opendir
#define readdir qapk_readdir
#define closedir qapk_closedir
#define mmap qapk_mmap
#define unlink qapk_unlink
#define rename qapk_rename
