/*
 * Copyright (C) 2026 Lenik <ecc2@bodz.net>
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef ECC2_ENGINE_H
#define ECC2_ENGINE_H

#include "format.h"

#include <stdbool.h>
#include <stdint.h>

/* Exit / status codes returned by engine operations */
enum ecc2_status {
    ECC2_OK = 0,
    ECC2_ERR_IO = 1,
    ECC2_ERR_REPAIRABLE = 2,
    ECC2_ERR_UNREPAIRABLE = 3,
};

typedef struct ecc2_create_opts {
    const char *input_path;
    const char *output_path; /* NULL => <input_path>.ecc2 */
    uint32_t block_size;
    uint32_t bit_count;
    uint32_t threads; /* 0 => auto */
} ecc2_create_opts;

typedef struct ecc2_verify_opts {
    const char *ecc2_path;
    const char *target_path; /* NULL => auto-resolve */
    uint32_t threads;        /* 0 => auto */
} ecc2_verify_opts;

typedef struct ecc2_repair_opts {
    const char *ecc2_path;
    const char *target_path; /* NULL => auto-resolve */
    uint32_t threads;        /* 0 => auto */
    bool inplace;
    bool force; /* allow overwriting existing .bak */
} ecc2_repair_opts;

typedef struct ecc2_stats {
    uint64_t file_size;
    uint64_t ecc2_size;
    uint64_t total_blocks;
    uint64_t intact_blocks;
    uint64_t corrupted_blocks;
    uint64_t repaired_blocks;
    uint64_t unrepairable_blocks;
    uint64_t data_bits_fixed;
    uint64_t parity_bits_fixed;
    uint32_t block_size;
    uint32_t bit_count;
    uint32_t threads_used;
    double elapsed_sec;
    char *resolved_output; /* heap-allocated output/target/bak path info, caller frees */
    char *backup_path;     /* non-NULL when .bak was created, caller frees */
} ecc2_stats;

uint32_t ecc2_detect_cpus(void);

void ecc2_stats_free(ecc2_stats *st);

int ecc2_run_create(const ecc2_create_opts *opts, ecc2_stats *stats, char *errbuf,
                    size_t errbuf_len);

int ecc2_run_verify(const ecc2_verify_opts *opts, ecc2_stats *stats, char *errbuf,
                    size_t errbuf_len);

int ecc2_run_repair(const ecc2_repair_opts *opts, ecc2_stats *stats, char *errbuf,
                    size_t errbuf_len);

int ecc2_run_info(const char *ecc2_path, ecc2_header *hdr_out, uint64_t *ecc2_size_out,
                  char *errbuf, size_t errbuf_len);

#endif /* ECC2_ENGINE_H */
