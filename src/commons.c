/*
 * Copyright (C) 2026 Lenik <ecc2@bodz.net>
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64

#include "commons.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

int ecc2_parse_byte_size(const char *str, uint64_t *out) {
    if (!str || !*str || !out) {
        return -1;
    }

    while (isspace((unsigned char)*str)) {
        str++;
    }
    if (*str == '\0' || *str == '-' || *str == '+') {
        return -1;
    }

    errno = 0;
    char *end = NULL;
    unsigned long long val = strtoull(str, &end, 10);
    if (errno == ERANGE || end == str) {
        return -1;
    }

    uint64_t mult = 1;
    if (*end != '\0') {
        char c = (char)tolower((unsigned char)*end);
        const char *rest = end + 1;
        if (c == 'k') {
            mult = 1024ULL;
        } else if (c == 'm') {
            mult = 1024ULL * 1024ULL;
        } else if (c == 'g') {
            mult = 1024ULL * 1024ULL * 1024ULL;
        } else if (c == 'b') {
            mult = 1;
            if (*rest != '\0') {
                return -1;
            }
            rest = end; /* skip suffix check below */
        } else {
            return -1;
        }

        if (c != 'b' && *rest != '\0') {
            /* Accept optional "b" or "ib" (case-insensitive) */
            if (tolower((unsigned char)rest[0]) == 'b' && rest[1] == '\0') {
                /* ok */
            } else if (tolower((unsigned char)rest[0]) == 'i' &&
                       tolower((unsigned char)rest[1]) == 'b' && rest[2] == '\0') {
                /* ok */
            } else {
                return -1;
            }
        }
    }

    if (val > UINT64_MAX / mult) {
        return -1;
    }
    *out = (uint64_t)val * mult;
    return 0;
}

int ecc2_parse_u32(const char *str, uint32_t *out) {
    if (!str || !*str || !out) {
        return -1;
    }
    while (isspace((unsigned char)*str)) {
        str++;
    }
    if (*str == '\0' || *str == '-' || *str == '+') {
        return -1;
    }

    errno = 0;
    char *end = NULL;
    unsigned long long val = strtoull(str, &end, 10);
    if (errno == ERANGE || end == str || *end != '\0' || val > UINT32_MAX) {
        return -1;
    }
    *out = (uint32_t)val;
    return 0;
}

char *ecc2_format_bytes(uint64_t bytes, char *buf, size_t buf_size) {
    static const char *const units[] = {"B", "KiB", "MiB", "GiB", "TiB", "PiB"};
    double v = (double)bytes;
    size_t u = 0;
    while (v >= 1024.0 && u + 1 < sizeof(units) / sizeof(units[0])) {
        v /= 1024.0;
        u++;
    }
    if (u == 0 || (bytes % (1ULL << (10 * u))) == 0) {
        snprintf(buf, buf_size, "%llu %s", (unsigned long long)(bytes >> (10 * u)), units[u]);
    } else {
        snprintf(buf, buf_size, "%.2f %s", v, units[u]);
    }
    return buf;
}

const char *ecc2_basename_ptr(const char *path) {
    if (!path) {
        return "";
    }
    const char *slash = strrchr(path, '/');
#ifdef _WIN32
    const char *bslash = strrchr(path, '\\');
    if (bslash && (!slash || bslash > slash)) {
        slash = bslash;
    }
#endif
    return slash ? slash + 1 : path;
}

char *ecc2_str_concat(const char *a, const char *b) {
    size_t la = strlen(a);
    size_t lb = strlen(b);
    char *res = malloc(la + lb + 1);
    if (!res) {
        return NULL;
    }
    memcpy(res, a, la);
    memcpy(res + la, b, lb + 1);
    return res;
}

char *ecc2_sibling_path(const char *base_path, const char *new_name) {
    const char *base = ecc2_basename_ptr(base_path);
    size_t dir_len = (size_t)(base - base_path);
    size_t name_len = strlen(new_name);
    char *res = malloc(dir_len + name_len + 1);
    if (!res) {
        return NULL;
    }
    if (dir_len > 0) {
        memcpy(res, base_path, dir_len);
    }
    memcpy(res + dir_len, new_name, name_len + 1);
    return res;
}

bool ecc2_has_suffix(const char *str, const char *suffix) {
    if (!str || !suffix) {
        return false;
    }
    size_t ls = strlen(str);
    size_t lx = strlen(suffix);
    if (lx > ls) {
        return false;
    }
    return memcmp(str + ls - lx, suffix, lx) == 0;
}

int ecc2_fseek64(FILE *f, int64_t offset, int whence) {
#ifdef _WIN32
    return _fseeki64(f, offset, whence);
#else
    return fseeko(f, (off_t)offset, whence);
#endif
}

int64_t ecc2_ftell64(FILE *f) {
#ifdef _WIN32
    return (int64_t)_ftelli64(f);
#else
    return (int64_t)ftello(f);
#endif
}

int ecc2_file_size(const char *path, uint64_t *out_size) {
#ifdef _WIN32
    struct __stat64 st;
    if (_stat64(path, &st) != 0) {
        return -1;
    }
#else
    struct stat st;
    if (stat(path, &st) != 0) {
        return -1;
    }
#endif
    if (!S_ISREG(st.st_mode)) {
        errno = EINVAL;
        return -1;
    }
    if (st.st_size < 0) {
        errno = EOVERFLOW;
        return -1;
    }
    *out_size = (uint64_t)st.st_size;
    return 0;
}

bool ecc2_file_exists(const char *path) {
#ifdef _WIN32
    struct __stat64 st;
    return _stat64(path, &st) == 0;
#else
    struct stat st;
    return stat(path, &st) == 0;
#endif
}

void ecc2_copy_permissions(const char *src_path, const char *dst_path) {
#ifndef _WIN32
    struct stat st;
    if (stat(src_path, &st) == 0) {
        (void)chmod(dst_path, st.st_mode & 07777);
    }
#else
    (void)src_path;
    (void)dst_path;
#endif
}
