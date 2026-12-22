/*
 * Copyright (C) 2026 Lenik <ecc2@bodz.net>
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef ECC2_XXH3_H
#define ECC2_XXH3_H

#include <stddef.h>
#include <stdint.h>

/*
 * Standard XXH3 64-bit hash (seed = 0, compatible with xxHash v0.8.x).
 */
uint64_t ecc2_xxh3_64bits(const void *data, size_t len);

#endif /* ECC2_XXH3_H */
