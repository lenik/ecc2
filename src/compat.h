/*
 * Copyright (C) 2026 Lenik <ecc2@bodz.net>
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef ECC2_COMPAT_H
#define ECC2_COMPAT_H

#include "config.h"

#ifdef HAVE_BAS_C
#include <bas/locale/i18n.h>
#include <bas/log/uselog.h>
#include <bas/proc/env.h>
#else
#include <stdio.h>

#ifndef _
#define _(s) (s)
#endif

static inline void init_i18n(const char *localedir) {
    (void)localedir;
}

extern int ecc2_log_level;

static inline void log_more(void) {
    ecc2_log_level++;
}

static inline void log_less(void) {
    ecc2_log_level--;
}

#define loginfo_fmt(fmt, ...)                                           \
    do {                                                                \
        if (ecc2_log_level >= 1) {                                      \
            fprintf(stderr, "[ecc2] INFO: " fmt "\n", ##__VA_ARGS__);   \
        }                                                               \
    } while (0)

#define logwarn_fmt(fmt, ...)                                           \
    do {                                                                \
        if (ecc2_log_level >= 0) {                                      \
            fprintf(stderr, "[ecc2] WARN: " fmt "\n", ##__VA_ARGS__);   \
        }                                                               \
    } while (0)

#define logerror_fmt(fmt, ...)                                          \
    do {                                                                \
        if (ecc2_log_level >= -1) {                                     \
            fprintf(stderr, "[ecc2] ERROR: " fmt "\n", ##__VA_ARGS__);  \
        }                                                               \
    } while (0)

#endif /* HAVE_BAS_C */

#endif /* ECC2_COMPAT_H */
