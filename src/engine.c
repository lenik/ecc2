/*
 * Copyright (C) 2026 Lenik <ecc2@bodz.net>
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64

#include "engine.h"
#include "bch.h"
#include "commons.h"
#include "xxh3.h"

#include <bas/log/uselog.h>

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <process.h>
#include <windows.h>
#define ecc2_getpid() ((unsigned long)_getpid())
#else
#include <unistd.h>
#define ecc2_getpid() ((unsigned long)getpid())
#endif

static double monotonic_sec(void) {
#ifdef _WIN32
    LARGE_INTEGER freq, cnt;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&cnt);
    return (double)cnt.QuadPart / (double)freq.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
#endif
}

uint32_t ecc2_detect_cpus(void) {
#ifdef _WIN32
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    return si.dwNumberOfProcessors > 0 ? (uint32_t)si.dwNumberOfProcessors : 1u;
#else
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return (n > 0) ? (uint32_t)n : 1u;
#endif
}

static uint32_t resolve_threads(uint32_t requested, uint64_t total_blocks) {
    uint32_t t = (requested == 0) ? ecc2_detect_cpus() : requested;
    if (t == 0) {
        t = 1;
    }
    if (t > 256u) {
        t = 256u;
    }
    if (total_blocks > 0 && (uint64_t)t > total_blocks) {
        t = (uint32_t)total_blocks;
    }
    if (total_blocks == 0) {
        t = 1;
    }
    return t;
}

static uint32_t choose_batch_blocks(uint32_t block_size, uint32_t threads) {
    /* Aim for ~8 MiB per batch while keeping >= 4 blocks per thread when possible */
    const uint64_t target_bytes = 8ULL * 1024ULL * 1024ULL;
    const uint64_t max_bytes = 64ULL * 1024ULL * 1024ULL;

    uint32_t by_mem = (uint32_t)(target_bytes / block_size);
    uint32_t by_thr = threads * 4u;
    uint32_t batch = (by_mem > by_thr) ? by_mem : by_thr;
    uint32_t cap = (uint32_t)(max_bytes / block_size);
    if (cap < threads) {
        cap = threads;
    }
    if (batch > cap) {
        batch = cap;
    }
    if (batch < 1u) {
        batch = 1u;
    }
    return batch;
}

void ecc2_stats_free(ecc2_stats *st) {
    if (!st) {
        return;
    }
    free(st->resolved_output);
    free(st->backup_path);
    st->resolved_output = NULL;
    st->backup_path = NULL;
}

static void set_err_fmt(char *errbuf, size_t len, const char *msg) {
    if (errbuf && len > 0) {
        snprintf(errbuf, len, "%s", msg);
    }
}

static void set_err_errno(char *errbuf, size_t len, const char *prefix, const char *path) {
    if (errbuf && len > 0) {
        snprintf(errbuf, len, "%s '%s': %s", prefix, path, strerror(errno));
    }
}

/* ---------------- Multi-threaded batch worker pool ---------------- */

typedef void (*batch_item_fn)(void *ctx, uint32_t idx);

typedef struct work_pool {
    pthread_mutex_t mu;
    pthread_cond_t work_cv;
    pthread_cond_t done_cv;
    pthread_t *workers;
    uint32_t num_workers;
    uint64_t generation;
    int shutdown;

    batch_item_fn fn;
    void *job_ctx;
    uint32_t batch_count;
    uint32_t next_idx;
    uint32_t done_items;
} work_pool;

static void *worker_main(void *arg) {
    work_pool *pool = (work_pool *)arg;
    uint64_t my_gen = 0;

    pthread_mutex_lock(&pool->mu);
    for (;;) {
        while (!pool->shutdown && my_gen == pool->generation) {
            pthread_cond_wait(&pool->work_cv, &pool->mu);
        }
        if (pool->shutdown) {
            break;
        }
        my_gen = pool->generation;

        while (pool->next_idx < pool->batch_count) {
            uint32_t idx = pool->next_idx++;
            batch_item_fn fn = pool->fn;
            void *job_ctx = pool->job_ctx;
            pthread_mutex_unlock(&pool->mu);

            fn(job_ctx, idx);

            pthread_mutex_lock(&pool->mu);
            pool->done_items++;
            if (pool->done_items == pool->batch_count) {
                pthread_cond_signal(&pool->done_cv);
            }
        }
    }
    pthread_mutex_unlock(&pool->mu);
    return NULL;
}

static int pool_init(work_pool *pool, uint32_t total_threads) {
    memset(pool, 0, sizeof(*pool));
    if (total_threads <= 1u) {
        return 0;
    }

    if (pthread_mutex_init(&pool->mu, NULL) != 0) {
        return -1;
    }
    if (pthread_cond_init(&pool->work_cv, NULL) != 0) {
        pthread_mutex_destroy(&pool->mu);
        return -1;
    }
    if (pthread_cond_init(&pool->done_cv, NULL) != 0) {
        pthread_cond_destroy(&pool->work_cv);
        pthread_mutex_destroy(&pool->mu);
        return -1;
    }

    uint32_t nw = total_threads - 1u;
    pool->workers = calloc(nw, sizeof(pthread_t));
    if (!pool->workers) {
        pthread_cond_destroy(&pool->done_cv);
        pthread_cond_destroy(&pool->work_cv);
        pthread_mutex_destroy(&pool->mu);
        return -1;
    }

    for (uint32_t i = 0; i < nw; i++) {
        if (pthread_create(&pool->workers[i], NULL, worker_main, pool) != 0) {
            pool->num_workers = i;
            break;
        }
        pool->num_workers = i + 1u;
    }
    return 0;
}

static void pool_run_batch(work_pool *pool, uint32_t count, batch_item_fn fn, void *job_ctx) {
    if (count == 0) {
        return;
    }
    if (pool->num_workers == 0 || count == 1u) {
        for (uint32_t i = 0; i < count; i++) {
            fn(job_ctx, i);
        }
        return;
    }

    pthread_mutex_lock(&pool->mu);
    pool->fn = fn;
    pool->job_ctx = job_ctx;
    pool->batch_count = count;
    pool->next_idx = 0;
    pool->done_items = 0;
    pool->generation++;
    pthread_cond_broadcast(&pool->work_cv);

    /* Main thread participates in stealing work */
    while (pool->next_idx < pool->batch_count) {
        uint32_t idx = pool->next_idx++;
        pthread_mutex_unlock(&pool->mu);

        fn(job_ctx, idx);

        pthread_mutex_lock(&pool->mu);
        pool->done_items++;
    }

    while (pool->done_items < pool->batch_count) {
        pthread_cond_wait(&pool->done_cv, &pool->mu);
    }
    pthread_mutex_unlock(&pool->mu);
}

static void pool_destroy(work_pool *pool) {
    if (!pool->workers) {
        return;
    }
    pthread_mutex_lock(&pool->mu);
    pool->shutdown = 1;
    pthread_cond_broadcast(&pool->work_cv);
    pthread_mutex_unlock(&pool->mu);

    for (uint32_t i = 0; i < pool->num_workers; i++) {
        pthread_join(pool->workers[i], NULL);
    }
    free(pool->workers);
    pool->workers = NULL;
    pthread_cond_destroy(&pool->done_cv);
    pthread_cond_destroy(&pool->work_cv);
    pthread_mutex_destroy(&pool->mu);
}

/* ---------------- File I/O helpers ---------------- */

static int read_blocks_padded(FILE *f, uint8_t *buf, uint32_t block_size, uint64_t start_block,
                              uint32_t n_blocks, uint64_t file_size, uint32_t *valid_lens) {
    for (uint32_t i = 0; i < n_blocks; i++) {
        uint64_t off = (start_block + i) * (uint64_t)block_size;
        uint64_t rem = file_size - off;
        uint32_t want = (rem >= block_size) ? block_size : (uint32_t)rem;
        uint8_t *dst = buf + (size_t)i * block_size;
        if (fread(dst, 1, want, f) != want) {
            return -1;
        }
        if (want < block_size) {
            memset(dst + want, 0, block_size - want);
        }
        if (valid_lens) {
            valid_lens[i] = want;
        }
    }
    return 0;
}

static int copy_file_prefix(FILE *src, FILE *dst, uint64_t nbytes) {
    uint8_t buf[65536];
    if (ecc2_fseek64(src, 0, SEEK_SET) != 0) {
        return -1;
    }
    uint64_t left = nbytes;
    while (left > 0) {
        size_t chunk = (left > sizeof(buf)) ? sizeof(buf) : (size_t)left;
        if (fread(buf, 1, chunk, src) != chunk) {
            return -1;
        }
        if (fwrite(buf, 1, chunk, dst) != chunk) {
            return -1;
        }
        left -= chunk;
    }
    return 0;
}

static int atomic_replace_file(const char *src_tmp, const char *dst_path) {
#ifdef _WIN32
    remove(dst_path);
#endif
    return rename(src_tmp, dst_path);
}

static char *make_temp_path(const char *target_path, const char *tag) {
    size_t n = strlen(target_path) + strlen(tag) + 32u;
    char *p = malloc(n);
    if (!p) {
        return NULL;
    }
    snprintf(p, n, "%s.%s.%lu", target_path, tag, ecc2_getpid());
    return p;
}

/* ---------------- CREATE ---------------- */

typedef struct create_job_ctx {
    const ecc2_bch_ctx *bch;
    const uint8_t *blocks;
    uint8_t *records;
    uint32_t block_size;
    uint32_t num_subblocks;
    size_t record_size;
} create_job_ctx;

static void create_block_worker(void *arg, uint32_t idx) {
    create_job_ctx *j = (create_job_ctx *)arg;
    const uint8_t *blk = j->blocks + (size_t)idx * j->block_size;
    uint8_t *rec = j->records + (size_t)idx * j->record_size;

    uint64_t h = ecc2_xxh3_64bits(blk, j->block_size);
    ecc2_put_le64(rec, h);
    ecc2_bch_encode_block(j->bch, blk, j->num_subblocks, rec + 8);
}

int ecc2_run_create(const ecc2_create_opts *opts, ecc2_stats *stats, char *errbuf,
                    size_t errbuf_len) {
    double t0 = monotonic_sec();
    if (stats) {
        memset(stats, 0, sizeof(*stats));
    }
    if (!opts || !opts->input_path) {
        set_err_fmt(errbuf, errbuf_len, "missing input file path");
        return ECC2_ERR_IO;
    }

    if (ecc2_validate_params(opts->block_size, opts->bit_count, errbuf, errbuf_len) != 0) {
        return ECC2_ERR_IO;
    }

    uint64_t file_size = 0;
    if (ecc2_file_size(opts->input_path, &file_size) != 0) {
        set_err_errno(errbuf, errbuf_len, "cannot access input file", opts->input_path);
        return ECC2_ERR_IO;
    }

    char *out_path = opts->output_path
                         ? ecc2_str_concat(opts->output_path, "")
                         : ecc2_str_concat(opts->input_path, ECC2_FILE_EXT);
    char *tmp_path = out_path ? make_temp_path(out_path, "ecc2tmp") : NULL;
    if (!out_path || !tmp_path) {
        free(out_path);
        free(tmp_path);
        set_err_fmt(errbuf, errbuf_len, "out of memory");
        return ECC2_ERR_IO;
    }

    uint32_t k = opts->block_size / ECC2_SUBBLOCK_SIZE;
    uint32_t t_sub = opts->bit_count / k;
    uint64_t block_count =
        (file_size == 0) ? 0u : ((file_size - 1u) / opts->block_size + 1u);

    ecc2_bch_ctx *bch = ecc2_bch_create(t_sub, ECC2_DEFAULT_GF_POLY);
    if (!bch) {
        free(out_path);
        free(tmp_path);
        set_err_fmt(errbuf, errbuf_len, "failed to initialize BCH codec");
        return ECC2_ERR_IO;
    }

    FILE *in_f = fopen(opts->input_path, "rb");
    if (!in_f) {
        set_err_errno(errbuf, errbuf_len, "cannot open input file", opts->input_path);
        ecc2_bch_destroy(bch);
        free(out_path);
        free(tmp_path);
        return ECC2_ERR_IO;
    }

    FILE *out_f = fopen(tmp_path, "wb");
    if (!out_f) {
        set_err_errno(errbuf, errbuf_len, "cannot create output file", tmp_path);
        fclose(in_f);
        ecc2_bch_destroy(bch);
        free(out_path);
        free(tmp_path);
        return ECC2_ERR_IO;
    }

    const char *base = ecc2_basename_ptr(opts->input_path);
    size_t base_len = strlen(base);
    if (base_len > ECC2_MAX_FILENAME_LEN) {
        base_len = ECC2_MAX_FILENAME_LEN;
    }

    ecc2_header hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.version = ECC2_FORMAT_VERSION;
    hdr.flags = 0;
    hdr.subblock_size = ECC2_SUBBLOCK_SIZE;
    hdr.block_size = opts->block_size;
    hdr.bit_count = opts->bit_count;
    hdr.gf_poly = ECC2_DEFAULT_GF_POLY;
    hdr.ecc_bytes_per_block = 2u * opts->bit_count;
    hdr.file_size = file_size;
    hdr.block_count = block_count;
    hdr.filename_len = (uint32_t)base_len;
    hdr.filename = malloc(base_len + 1u);
    if (!hdr.filename) {
        set_err_fmt(errbuf, errbuf_len, "out of memory");
        fclose(out_f);
        remove(tmp_path);
        fclose(in_f);
        ecc2_bch_destroy(bch);
        free(out_path);
        free(tmp_path);
        return ECC2_ERR_IO;
    }
    memcpy(hdr.filename, base, base_len);
    hdr.filename[base_len] = '\0';

    int rc = ECC2_OK;
    if (ecc2_header_write(out_f, &hdr) != 0) {
        set_err_errno(errbuf, errbuf_len, "failed writing header to", tmp_path);
        rc = ECC2_ERR_IO;
    }

    uint32_t threads = resolve_threads(opts->threads, block_count);
    uint32_t batch_cap = choose_batch_blocks(opts->block_size, threads);
    size_t rec_size = ecc2_header_record_size(&hdr);

    uint8_t *blk_buf = NULL;
    uint8_t *rec_buf = NULL;
    work_pool pool;
    memset(&pool, 0, sizeof(pool));

    if (rc == ECC2_OK && block_count > 0) {
        blk_buf = malloc((size_t)batch_cap * opts->block_size);
        rec_buf = malloc((size_t)batch_cap * rec_size);
        if (!blk_buf || !rec_buf || pool_init(&pool, threads) != 0) {
            set_err_fmt(errbuf, errbuf_len, "failed allocating buffers or thread pool");
            rc = ECC2_ERR_IO;
        }
    }

    loginfo_fmt("create: %s -> %s (size=%llu, block=%u, bits=%u, blocks=%llu, threads=%u)",
                opts->input_path, out_path, (unsigned long long)file_size, opts->block_size,
                opts->bit_count, (unsigned long long)block_count, threads);

    uint64_t done = 0;
    while (rc == ECC2_OK && done < block_count) {
        uint64_t left = block_count - done;
        uint32_t n = (left > batch_cap) ? batch_cap : (uint32_t)left;

        if (read_blocks_padded(in_f, blk_buf, opts->block_size, done, n, file_size, NULL) != 0) {
            set_err_errno(errbuf, errbuf_len, "read error on", opts->input_path);
            rc = ECC2_ERR_IO;
            break;
        }

        create_job_ctx job = {
            .bch = bch,
            .blocks = blk_buf,
            .records = rec_buf,
            .block_size = opts->block_size,
            .num_subblocks = k,
            .record_size = rec_size,
        };
        pool_run_batch(&pool, n, create_block_worker, &job);

        if (fwrite(rec_buf, rec_size, n, out_f) != n) {
            set_err_errno(errbuf, errbuf_len, "write error on", tmp_path);
            rc = ECC2_ERR_IO;
            break;
        }
        done += n;
    }

    pool_destroy(&pool);
    free(blk_buf);
    free(rec_buf);
    fclose(in_f);

    if (rc == ECC2_OK) {
        if (fflush(out_f) != 0 || fclose(out_f) != 0) {
            set_err_errno(errbuf, errbuf_len, "failed closing", tmp_path);
            remove(tmp_path);
            rc = ECC2_ERR_IO;
        } else if (atomic_replace_file(tmp_path, out_path) != 0) {
            set_err_errno(errbuf, errbuf_len, "failed renaming output to", out_path);
            remove(tmp_path);
            rc = ECC2_ERR_IO;
        }
    } else {
        fclose(out_f);
        remove(tmp_path);
    }

    if (rc == ECC2_OK && stats) {
        stats->file_size = file_size;
        stats->ecc2_size = ecc2_header_expected_ecc2_size(&hdr);
        stats->total_blocks = block_count;
        stats->block_size = opts->block_size;
        stats->bit_count = opts->bit_count;
        stats->threads_used = threads;
        stats->elapsed_sec = monotonic_sec() - t0;
        stats->resolved_output = out_path;
        out_path = NULL;
    }

    ecc2_header_free(&hdr);
    ecc2_bch_destroy(bch);
    free(out_path);
    free(tmp_path);
    return rc;
}

/* ---------------- VERIFY & REPAIR shared helpers ---------------- */

enum block_outcome {
    BLK_INTACT = 0,
    BLK_REPAIRED = 1,
    BLK_UNREPAIRABLE = 2,
};

typedef struct block_check_info {
    uint8_t outcome;
    uint32_t data_bits_fixed;
    uint32_t parity_bits_fixed;
    uint32_t bad_subblocks;
} block_check_info;

typedef struct check_job_ctx {
    const ecc2_bch_ctx *bch;
    uint8_t *blocks;
    const uint8_t *records;
    const uint32_t *valid_lens;
    block_check_info *outcomes;
    uint32_t block_size;
    uint32_t num_subblocks;
    size_t record_size;
} check_job_ctx;

static void check_block_worker(void *arg, uint32_t idx) {
    check_job_ctx *j = (check_job_ctx *)arg;
    uint8_t *blk = j->blocks + (size_t)idx * j->block_size;
    const uint8_t *rec = j->records + (size_t)idx * j->record_size;
    block_check_info *info = &j->outcomes[idx];
    memset(info, 0, sizeof(*info));

    uint64_t want_hash = ecc2_get_le64(rec);
    uint64_t got_hash = ecc2_xxh3_64bits(blk, j->block_size);

    if (got_hash == want_hash) {
        info->outcome = BLK_INTACT;
        return;
    }

    ecc2_decode_result dec;
    if (ecc2_bch_decode_block(j->bch, blk, j->num_subblocks, rec + 8, &want_hash, &dec) != 0) {
        info->outcome = BLK_UNREPAIRABLE;
        info->bad_subblocks = dec.bad_subblocks;
        return;
    }

    /* Extra safety check on partial final block: zero-padded tail must remain zero */
    uint32_t valid_len = j->valid_lens[idx];
    if (valid_len < j->block_size) {
        for (uint32_t k = valid_len; k < j->block_size; k++) {
            if (blk[k] != 0) {
                info->outcome = BLK_UNREPAIRABLE;
                return;
            }
        }
    }

    info->outcome = BLK_REPAIRED;
    info->data_bits_fixed = dec.data_bits_fixed;
    info->parity_bits_fixed = dec.parity_bits_fixed;
    info->bad_subblocks = dec.bad_subblocks;
}

/*
 * Open and validate .ecc2 file + resolve and check target file size.
 * Leaves *ecc2_f positioned at the first block record.
 */
static int open_ecc2_and_target(const char *ecc2_path, const char *explicit_target,
                                FILE **ecc2_f_out, ecc2_header *hdr_out, uint64_t *ecc2_size_out,
                                char **target_path_out, char *errbuf, size_t errbuf_len) {
    uint64_t ecc2_size = 0;
    if (ecc2_file_size(ecc2_path, &ecc2_size) != 0) {
        set_err_errno(errbuf, errbuf_len, "cannot access ecc2 file", ecc2_path);
        return -1;
    }

    FILE *ef = fopen(ecc2_path, "rb");
    if (!ef) {
        set_err_errno(errbuf, errbuf_len, "cannot open ecc2 file", ecc2_path);
        return -1;
    }

    if (ecc2_header_read(ef, hdr_out, errbuf, errbuf_len) != 0) {
        fclose(ef);
        return -1;
    }

    uint64_t expected_ecc2 = ecc2_header_expected_ecc2_size(hdr_out);
    if (ecc2_size != expected_ecc2) {
        if (errbuf && errbuf_len > 0) {
            snprintf(errbuf, errbuf_len,
                     "corrupted or truncated ecc2 file '%s': size is %llu bytes, expected %llu",
                     ecc2_path, (unsigned long long)ecc2_size, (unsigned long long)expected_ecc2);
        }
        ecc2_header_free(hdr_out);
        fclose(ef);
        return -1;
    }

    char *tpath = ecc2_resolve_target_path(ecc2_path, hdr_out, explicit_target);
    if (!tpath) {
        set_err_fmt(errbuf, errbuf_len, "cannot determine target data file path");
        ecc2_header_free(hdr_out);
        fclose(ef);
        return -1;
    }

    uint64_t actual_size = 0;
    if (ecc2_file_size(tpath, &actual_size) != 0) {
        set_err_errno(errbuf, errbuf_len, "cannot access target file", tpath);
        free(tpath);
        ecc2_header_free(hdr_out);
        fclose(ef);
        return -1;
    }

    if (actual_size != hdr_out->file_size) {
        if (errbuf && errbuf_len > 0) {
            snprintf(errbuf, errbuf_len,
                     "target file '%s' size mismatch: actual %llu bytes, expected %llu bytes",
                     tpath, (unsigned long long)actual_size,
                     (unsigned long long)hdr_out->file_size);
        }
        free(tpath);
        ecc2_header_free(hdr_out);
        fclose(ef);
        return -1;
    }

    *ecc2_f_out = ef;
    *ecc2_size_out = ecc2_size;
    *target_path_out = tpath;
    return 0;
}

/* ---------------- VERIFY ---------------- */

int ecc2_run_verify(const ecc2_verify_opts *opts, ecc2_stats *stats, char *errbuf,
                    size_t errbuf_len) {
    double t0 = monotonic_sec();
    if (stats) {
        memset(stats, 0, sizeof(*stats));
    }
    if (!opts || !opts->ecc2_path) {
        set_err_fmt(errbuf, errbuf_len, "missing .ecc2 file path");
        return ECC2_ERR_IO;
    }

    FILE *ecc2_f = NULL;
    ecc2_header hdr;
    uint64_t ecc2_size = 0;
    char *target_path = NULL;

    if (open_ecc2_and_target(opts->ecc2_path, opts->target_path, &ecc2_f, &hdr, &ecc2_size,
                             &target_path, errbuf, errbuf_len) != 0) {
        return ECC2_ERR_IO;
    }

    uint32_t k = hdr.block_size / ECC2_SUBBLOCK_SIZE;
    uint32_t t_sub = hdr.bit_count / k;
    ecc2_bch_ctx *bch = ecc2_bch_create(t_sub, hdr.gf_poly);
    if (!bch) {
        set_err_fmt(errbuf, errbuf_len, "invalid GF polynomial or BCH parameters in .ecc2 header");
        free(target_path);
        ecc2_header_free(&hdr);
        fclose(ecc2_f);
        return ECC2_ERR_IO;
    }

    FILE *data_f = fopen(target_path, "rb");
    if (!data_f) {
        set_err_errno(errbuf, errbuf_len, "cannot open target file", target_path);
        ecc2_bch_destroy(bch);
        free(target_path);
        ecc2_header_free(&hdr);
        fclose(ecc2_f);
        return ECC2_ERR_IO;
    }

    uint32_t threads = resolve_threads(opts->threads, hdr.block_count);
    uint32_t batch_cap = choose_batch_blocks(hdr.block_size, threads);
    size_t rec_size = ecc2_header_record_size(&hdr);

    uint8_t *blk_buf = NULL;
    uint8_t *rec_buf = NULL;
    uint32_t *valid_lens = NULL;
    block_check_info *outcomes = NULL;
    work_pool pool;
    memset(&pool, 0, sizeof(pool));

    int io_err = 0;
    if (hdr.block_count > 0) {
        blk_buf = malloc((size_t)batch_cap * hdr.block_size);
        rec_buf = malloc((size_t)batch_cap * rec_size);
        valid_lens = malloc((size_t)batch_cap * sizeof(uint32_t));
        outcomes = malloc((size_t)batch_cap * sizeof(*outcomes));
        if (!blk_buf || !rec_buf || !valid_lens || !outcomes || pool_init(&pool, threads) != 0) {
            set_err_fmt(errbuf, errbuf_len, "failed allocating buffers or thread pool");
            io_err = 1;
        }
    }

    loginfo_fmt("verify: %s using %s (blocks=%llu, block=%u, bits=%u, threads=%u)", target_path,
                opts->ecc2_path, (unsigned long long)hdr.block_count, hdr.block_size, hdr.bit_count,
                threads);

    uint64_t intact = 0, corrupted = 0, repairable = 0, unrepairable = 0;
    uint64_t data_bits = 0, parity_bits = 0;

    uint64_t done = 0;
    while (!io_err && done < hdr.block_count) {
        uint64_t left = hdr.block_count - done;
        uint32_t n = (left > batch_cap) ? batch_cap : (uint32_t)left;

        if (read_blocks_padded(data_f, blk_buf, hdr.block_size, done, n, hdr.file_size,
                               valid_lens) != 0) {
            set_err_errno(errbuf, errbuf_len, "read error on", target_path);
            io_err = 1;
            break;
        }
        if (fread(rec_buf, rec_size, n, ecc2_f) != n) {
            set_err_errno(errbuf, errbuf_len, "read error on", opts->ecc2_path);
            io_err = 1;
            break;
        }

        check_job_ctx job = {
            .bch = bch,
            .blocks = blk_buf,
            .records = rec_buf,
            .valid_lens = valid_lens,
            .outcomes = outcomes,
            .block_size = hdr.block_size,
            .num_subblocks = k,
            .record_size = rec_size,
        };
        pool_run_batch(&pool, n, check_block_worker, &job);

        for (uint32_t i = 0; i < n; i++) {
            uint64_t bidx = done + i;
            if (outcomes[i].outcome == BLK_INTACT) {
                intact++;
            } else if (outcomes[i].outcome == BLK_REPAIRED) {
                corrupted++;
                repairable++;
                data_bits += outcomes[i].data_bits_fixed;
                parity_bits += outcomes[i].parity_bits_fixed;
                logwarn_fmt("block #%llu (offset 0x%llx): CORRUPTED, repairable (%u data bit%s, "
                            "%u/%u sub-blocks affected)",
                            (unsigned long long)bidx,
                            (unsigned long long)(bidx * hdr.block_size),
                            outcomes[i].data_bits_fixed,
                            outcomes[i].data_bits_fixed == 1u ? "" : "s",
                            outcomes[i].bad_subblocks, k);
            } else {
                corrupted++;
                unrepairable++;
                logerror_fmt("block #%llu (offset 0x%llx): CORRUPTED, UNREPAIRABLE",
                             (unsigned long long)bidx,
                             (unsigned long long)(bidx * hdr.block_size));
            }
        }
        done += n;
    }

    pool_destroy(&pool);
    free(blk_buf);
    free(rec_buf);
    free(valid_lens);
    free(outcomes);
    fclose(data_f);
    fclose(ecc2_f);
    ecc2_bch_destroy(bch);

    int rc = ECC2_OK;
    if (io_err) {
        rc = ECC2_ERR_IO;
    } else if (unrepairable > 0) {
        rc = ECC2_ERR_UNREPAIRABLE;
    } else if (repairable > 0) {
        rc = ECC2_ERR_REPAIRABLE;
    }

    if (stats) {
        stats->file_size = hdr.file_size;
        stats->ecc2_size = ecc2_size;
        stats->total_blocks = hdr.block_count;
        stats->intact_blocks = intact;
        stats->corrupted_blocks = corrupted;
        stats->repaired_blocks = repairable;
        stats->unrepairable_blocks = unrepairable;
        stats->data_bits_fixed = data_bits;
        stats->parity_bits_fixed = parity_bits;
        stats->block_size = hdr.block_size;
        stats->bit_count = hdr.bit_count;
        stats->threads_used = threads;
        stats->elapsed_sec = monotonic_sec() - t0;
        stats->resolved_output = target_path;
        target_path = NULL;
    }

    ecc2_header_free(&hdr);
    free(target_path);
    return rc;
}

/* ---------------- REPAIR ---------------- */

int ecc2_run_repair(const ecc2_repair_opts *opts, ecc2_stats *stats, char *errbuf,
                    size_t errbuf_len) {
    double t0 = monotonic_sec();
    if (stats) {
        memset(stats, 0, sizeof(*stats));
    }
    if (!opts || !opts->ecc2_path) {
        set_err_fmt(errbuf, errbuf_len, "missing .ecc2 file path");
        return ECC2_ERR_IO;
    }

    FILE *ecc2_f = NULL;
    ecc2_header hdr;
    uint64_t ecc2_size = 0;
    char *target_path = NULL;

    if (open_ecc2_and_target(opts->ecc2_path, opts->target_path, &ecc2_f, &hdr, &ecc2_size,
                             &target_path, errbuf, errbuf_len) != 0) {
        return ECC2_ERR_IO;
    }

    uint32_t k = hdr.block_size / ECC2_SUBBLOCK_SIZE;
    uint32_t t_sub = hdr.bit_count / k;
    ecc2_bch_ctx *bch = ecc2_bch_create(t_sub, hdr.gf_poly);
    if (!bch) {
        set_err_fmt(errbuf, errbuf_len, "invalid GF polynomial or BCH parameters in .ecc2 header");
        free(target_path);
        ecc2_header_free(&hdr);
        fclose(ecc2_f);
        return ECC2_ERR_IO;
    }

    FILE *data_f = fopen(target_path, opts->inplace ? "r+b" : "rb");
    if (!data_f) {
        set_err_errno(errbuf, errbuf_len, "cannot open target file", target_path);
        ecc2_bch_destroy(bch);
        free(target_path);
        ecc2_header_free(&hdr);
        fclose(ecc2_f);
        return ECC2_ERR_IO;
    }

    uint32_t threads = resolve_threads(opts->threads, hdr.block_count);
    uint32_t batch_cap = choose_batch_blocks(hdr.block_size, threads);
    size_t rec_size = ecc2_header_record_size(&hdr);

    uint8_t *blk_buf = NULL;
    uint8_t *rec_buf = NULL;
    uint32_t *valid_lens = NULL;
    block_check_info *outcomes = NULL;
    work_pool pool;
    memset(&pool, 0, sizeof(pool));

    int io_err = 0;
    if (hdr.block_count > 0) {
        blk_buf = malloc((size_t)batch_cap * hdr.block_size);
        rec_buf = malloc((size_t)batch_cap * rec_size);
        valid_lens = malloc((size_t)batch_cap * sizeof(uint32_t));
        outcomes = malloc((size_t)batch_cap * sizeof(*outcomes));
        if (!blk_buf || !rec_buf || !valid_lens || !outcomes || pool_init(&pool, threads) != 0) {
            set_err_fmt(errbuf, errbuf_len, "failed allocating buffers or thread pool");
            io_err = 1;
        }
    }

    loginfo_fmt("repair (%s): %s using %s (blocks=%llu, block=%u, bits=%u, threads=%u)",
                opts->inplace ? "inplace" : "backup .bak", target_path, opts->ecc2_path,
                (unsigned long long)hdr.block_count, hdr.block_size, hdr.bit_count, threads);

    FILE *tmp_f = NULL;
    char *tmp_path = NULL;
    char *bak_path = NULL;

    uint64_t intact = 0, corrupted = 0, repaired = 0, unrepairable = 0;
    uint64_t data_bits = 0, parity_bits = 0;

    uint64_t done = 0;
    while (!io_err && done < hdr.block_count) {
        uint64_t left = hdr.block_count - done;
        uint32_t n = (left > batch_cap) ? batch_cap : (uint32_t)left;

        if (read_blocks_padded(data_f, blk_buf, hdr.block_size, done, n, hdr.file_size,
                               valid_lens) != 0) {
            set_err_errno(errbuf, errbuf_len, "read error on", target_path);
            io_err = 1;
            break;
        }
        if (fread(rec_buf, rec_size, n, ecc2_f) != n) {
            set_err_errno(errbuf, errbuf_len, "read error on", opts->ecc2_path);
            io_err = 1;
            break;
        }

        check_job_ctx job = {
            .bch = bch,
            .blocks = blk_buf,
            .records = rec_buf,
            .valid_lens = valid_lens,
            .outcomes = outcomes,
            .block_size = hdr.block_size,
            .num_subblocks = k,
            .record_size = rec_size,
        };
        pool_run_batch(&pool, n, check_block_worker, &job);

        uint32_t batch_repaired = 0;
        for (uint32_t i = 0; i < n; i++) {
            uint64_t bidx = done + i;
            if (outcomes[i].outcome == BLK_INTACT) {
                intact++;
            } else if (outcomes[i].outcome == BLK_REPAIRED) {
                corrupted++;
                repaired++;
                batch_repaired++;
                data_bits += outcomes[i].data_bits_fixed;
                parity_bits += outcomes[i].parity_bits_fixed;
                loginfo_fmt("block #%llu (offset 0x%llx): REPAIRED (%u data bit%s fixed)",
                            (unsigned long long)bidx,
                            (unsigned long long)(bidx * hdr.block_size),
                            outcomes[i].data_bits_fixed,
                            outcomes[i].data_bits_fixed == 1u ? "" : "s");
            } else {
                corrupted++;
                unrepairable++;
                logerror_fmt("block #%llu (offset 0x%llx): UNREPAIRABLE",
                             (unsigned long long)bidx,
                             (unsigned long long)(bidx * hdr.block_size));
            }
        }

        if (opts->inplace) {
            if (batch_repaired > 0) {
                for (uint32_t i = 0; i < n; i++) {
                    if (outcomes[i].outcome == BLK_REPAIRED) {
                        int64_t off = (int64_t)((done + i) * (uint64_t)hdr.block_size);
                        if (ecc2_fseek64(data_f, off, SEEK_SET) != 0 ||
                            fwrite(blk_buf + (size_t)i * hdr.block_size, 1, valid_lens[i],
                                   data_f) != valid_lens[i]) {
                            set_err_errno(errbuf, errbuf_len, "write error on", target_path);
                            io_err = 1;
                            break;
                        }
                    }
                }
                if (!io_err && done + n < hdr.block_count) {
                    int64_t next_off = (int64_t)((done + n) * (uint64_t)hdr.block_size);
                    if (ecc2_fseek64(data_f, next_off, SEEK_SET) != 0) {
                        set_err_errno(errbuf, errbuf_len, "seek error on", target_path);
                        io_err = 1;
                    }
                }
            }
        } else {
            /* Lazy temp-file creation: only allocate .tmp once a repairable block appears */
            if (!tmp_f && batch_repaired > 0 && unrepairable == 0) {
                bak_path = ecc2_str_concat(target_path, ".bak");
                tmp_path = make_temp_path(target_path, "ecc2repair");
                if (!bak_path || !tmp_path) {
                    set_err_fmt(errbuf, errbuf_len, "out of memory");
                    io_err = 1;
                    break;
                }
                if (!opts->force && ecc2_file_exists(bak_path)) {
                    if (errbuf && errbuf_len > 0) {
                        snprintf(errbuf, errbuf_len,
                                 "backup file '%s' already exists (remove it, pass --force, or "
                                 "use --inplace)",
                                 bak_path);
                    }
                    io_err = 1;
                    break;
                }
                tmp_f = fopen(tmp_path, "wb");
                if (!tmp_f) {
                    set_err_errno(errbuf, errbuf_len, "cannot create temp repair file", tmp_path);
                    io_err = 1;
                    break;
                }
                if (done > 0) {
                    uint64_t prefix_bytes = done * (uint64_t)hdr.block_size;
                    if (copy_file_prefix(data_f, tmp_f, prefix_bytes) != 0) {
                        set_err_errno(errbuf, errbuf_len, "failed copying intact prefix to",
                                      tmp_path);
                        io_err = 1;
                        break;
                    }
                    int64_t next_off = (int64_t)((done + n) * (uint64_t)hdr.block_size);
                    if (done + n < hdr.block_count &&
                        ecc2_fseek64(data_f, next_off, SEEK_SET) != 0) {
                        set_err_errno(errbuf, errbuf_len, "seek error on", target_path);
                        io_err = 1;
                        break;
                    }
                }
            }

            if (tmp_f && unrepairable == 0) {
                for (uint32_t i = 0; i < n; i++) {
                    if (fwrite(blk_buf + (size_t)i * hdr.block_size, 1, valid_lens[i], tmp_f) !=
                        valid_lens[i]) {
                        set_err_errno(errbuf, errbuf_len, "write error on", tmp_path);
                        io_err = 1;
                        break;
                    }
                }
            } else if (tmp_f && unrepairable > 0) {
                /* Abort temp file; keep scanning remaining blocks to report full damage */
                fclose(tmp_f);
                tmp_f = NULL;
                remove(tmp_path);
            }
        }

        done += n;
    }

    pool_destroy(&pool);
    free(blk_buf);
    free(rec_buf);
    free(valid_lens);
    free(outcomes);
    fclose(ecc2_f);
    ecc2_bch_destroy(bch);

    if (opts->inplace) {
        if (fflush(data_f) != 0 || fclose(data_f) != 0) {
            if (!io_err) {
                set_err_errno(errbuf, errbuf_len, "failed flushing repaired file", target_path);
                io_err = 1;
            }
        }
    } else {
        fclose(data_f);
        if (tmp_f) {
            if (io_err || unrepairable > 0) {
                fclose(tmp_f);
                remove(tmp_path);
            } else {
                if (fflush(tmp_f) != 0 || fclose(tmp_f) != 0) {
                    set_err_errno(errbuf, errbuf_len, "failed closing temp repair file", tmp_path);
                    remove(tmp_path);
                    io_err = 1;
                } else {
                    ecc2_copy_permissions(target_path, tmp_path);
                    if (atomic_replace_file(target_path, bak_path) != 0) {
                        set_err_errno(errbuf, errbuf_len, "failed creating backup", bak_path);
                        remove(tmp_path);
                        io_err = 1;
                    } else if (atomic_replace_file(tmp_path, target_path) != 0) {
                        set_err_errno(errbuf, errbuf_len, "failed installing repaired file",
                                      target_path);
                        /* Roll back original file from backup */
                        (void)rename(bak_path, target_path);
                        remove(tmp_path);
                        io_err = 1;
                    }
                }
            }
        }
    }

    int rc = ECC2_OK;
    if (io_err) {
        rc = ECC2_ERR_IO;
    } else if (unrepairable > 0) {
        rc = ECC2_ERR_UNREPAIRABLE;
    }

    if (stats) {
        stats->file_size = hdr.file_size;
        stats->ecc2_size = ecc2_size;
        stats->total_blocks = hdr.block_count;
        stats->intact_blocks = intact;
        stats->corrupted_blocks = corrupted;
        stats->repaired_blocks = repaired;
        stats->unrepairable_blocks = unrepairable;
        stats->data_bits_fixed = data_bits;
        stats->parity_bits_fixed = parity_bits;
        stats->block_size = hdr.block_size;
        stats->bit_count = hdr.bit_count;
        stats->threads_used = threads;
        stats->elapsed_sec = monotonic_sec() - t0;
        stats->resolved_output = target_path;
        target_path = NULL;
        if (!opts->inplace && rc == ECC2_OK && repaired > 0 && bak_path) {
            stats->backup_path = bak_path;
            bak_path = NULL;
        }
    }

    ecc2_header_free(&hdr);
    free(target_path);
    free(tmp_path);
    free(bak_path);
    return rc;
}

/* ---------------- INFO ---------------- */

int ecc2_run_info(const char *ecc2_path, ecc2_header *hdr_out, uint64_t *ecc2_size_out,
                  char *errbuf, size_t errbuf_len) {
    uint64_t ecc2_size = 0;
    if (ecc2_file_size(ecc2_path, &ecc2_size) != 0) {
        set_err_errno(errbuf, errbuf_len, "cannot access ecc2 file", ecc2_path);
        return ECC2_ERR_IO;
    }
    FILE *ef = fopen(ecc2_path, "rb");
    if (!ef) {
        set_err_errno(errbuf, errbuf_len, "cannot open ecc2 file", ecc2_path);
        return ECC2_ERR_IO;
    }
    if (ecc2_header_read(ef, hdr_out, errbuf, errbuf_len) != 0) {
        fclose(ef);
        return ECC2_ERR_IO;
    }
    fclose(ef);

    uint64_t expected_ecc2 = ecc2_header_expected_ecc2_size(hdr_out);
    if (ecc2_size != expected_ecc2) {
        if (errbuf && errbuf_len > 0) {
            snprintf(errbuf, errbuf_len,
                     "corrupted or truncated ecc2 file '%s': size is %llu bytes, expected %llu",
                     ecc2_path, (unsigned long long)ecc2_size, (unsigned long long)expected_ecc2);
        }
        ecc2_header_free(hdr_out);
        return ECC2_ERR_IO;
    }

    if (ecc2_size_out) {
        *ecc2_size_out = ecc2_size;
    }
    return ECC2_OK;
}
