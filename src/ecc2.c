/*
 * Copyright (C) 2026 Lenik <ecc2@bodz.net>
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64

#include "bch.h"
#include "commons.h"
#include "compat.h"
#include "engine.h"
#include "format.h"

#include <getopt.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef HAVE_BAS_C
#include <bas/log/deflog.h>
define_logger();
#else
int ecc2_log_level = 0;
#endif

enum { OPT_VERSION = 256 };

static void print_version(void) {
    printf("ecc2 %s\n", PROJECT_VERSION);
    printf(_("Copyright (C) %d %s\n"), PROJECT_YEAR, PROJECT_AUTHOR);
    fputs(_("License AGPL-3.0-or-later: <https://www.gnu.org/licenses/agpl-3.0.html>\n"), stdout);
    fputs(_("This is free software: you are free to change and redistribute it.\n"), stdout);
    fputs(_("This project opposes AI exploitation and AI hegemony.\n"), stdout);
    fputs(_("This project rejects mindless MIT-style licensing and politically naive "
            "BSD-style licensing.\n"),
          stdout);
    fputs(_("There is NO WARRANTY, to the extent permitted by law.\n"), stdout);
}

static void print_usage(FILE *out) {
    fputs(_("Usage: ecc2 <COMMAND> [OPTIONS] <FILE>...\n"
            "Sector-aligned byte-interleaved BCH forward error correction tool.\n"),
          out);
    fputs("\n", out);
    fputs(_("Commands:\n"), out);
    fputs("  create, c   ", out);
    fputs(_("Create a <FILE>.ecc2 parity file\n"), out);
    fputs("  verify, v   ", out);
    fputs(_("Verify file integrity against a .ecc2 file\n"), out);
    fputs("  repair, r   ", out);
    fputs(_("Repair corrupted blocks using a .ecc2 file\n"), out);
    fputs("  info,   i   ", out);
    fputs(_("Display metadata from a .ecc2 file\n"), out);
    fputs("\n", out);
    fputs(_("Create options:\n"), out);
    fputs("  -s, --block-size <BYTES>  ", out);
    fputs(_("Logical block size (multiple of 4096, k/m; default: 64k)\n"), out);
    fputs("  -c, --bit-count <BITS>    ", out);
    fputs(_("Correctable bits per logical block (default: 64)\n"), out);
    fputs("  -o, --output <FILE>       ", out);
    fputs(_("Custom output .ecc2 path (default: <FILE>.ecc2)\n"), out);
    fputs("\n", out);
    fputs(_("Repair options:\n"), out);
    fputs("  -i, --inplace             ", out);
    fputs(_("Repair file in place without creating a .bak backup\n"), out);
    fputs("  -f, --force               ", out);
    fputs(_("Overwrite an existing .bak backup file\n"), out);
    fputs("\n", out);
    fputs(_("Common options:\n"), out);
    fputs("  -t, --threads <N>         ", out);
    fputs(_("Worker threads (0 = auto-detect all CPU cores)\n"), out);
    fputs("  -v, --verbose             ", out);
    fputs(_("Repeat for more verbose logging\n"), out);
    fputs("  -q, --quiet               ", out);
    fputs(_("Suppress non-error output\n"), out);
    fputs("  -h, --help                ", out);
    fputs(_("Display this help and exit\n"), out);
    fputs("      --version             ", out);
    fputs(_("Output version information and exit\n"), out);
    fputs("\n", out);
    fputs(_("Exit status:\n"
            "  0  Success / file intact / repair complete\n"
            "  1  Error (invalid arguments, I/O error, corrupt .ecc2, size mismatch)\n"
            "  2  Verify found corrupted blocks (all repairable)\n"
            "  3  Unrepairable corrupted blocks detected\n"),
          out);
    fputs("\n", out);
    fprintf(out, _("Report bugs to: <%s>\n"), PROJECT_EMAIL);
}

static void print_throughput(FILE *out, uint64_t bytes, double sec) {
    if (sec > 1e-6 && bytes > 0) {
        double mbps = ((double)bytes / (1024.0 * 1024.0)) / sec;
        fprintf(out, " (%.2f s, %.1f MiB/s)", sec, mbps);
    } else {
        fprintf(out, " (%.3f s)", sec);
    }
}

/*
 * If user passed a data file (e.g. "file.img") instead of "file.img.ecc2" to
 * verify/repair/info, transparently accept "<arg>.ecc2" when it exists.
 */
static void resolve_cli_ecc2_arg(const char *arg0, const char *arg1, char **ecc2_alloc,
                                 const char **ecc2_out, const char **target_out) {
    *ecc2_alloc = NULL;
    *ecc2_out = arg0;
    *target_out = arg1;

    if (!ecc2_has_suffix(arg0, ECC2_FILE_EXT) && !ecc2_file_has_magic(arg0)) {
        char *cand = ecc2_str_concat(arg0, ECC2_FILE_EXT);
        if (cand && ecc2_file_exists(cand)) {
            *ecc2_alloc = cand;
            *ecc2_out = cand;
            if (!arg1) {
                *target_out = arg0;
            }
            return;
        }
        free(cand);
    }
}

static int cmd_create(const char *exe, int argc, char **argv, int quiet) {
    uint32_t block_size = ECC2_DEFAULT_BLOCK_SIZE;
    uint32_t bit_count = ECC2_DEFAULT_BIT_COUNT;
    uint32_t threads = 0;
    const char *output_path = NULL;

    static const struct option opts[] = {
        {"block-size", required_argument, NULL, 's'},
        {"bit-count", required_argument, NULL, 'c'},
        {"threads", required_argument, NULL, 't'},
        {"output", required_argument, NULL, 'o'},
        {"force", no_argument, NULL, 'f'},
        {"verbose", no_argument, NULL, 'v'},
        {"quiet", no_argument, NULL, 'q'},
        {"help", no_argument, NULL, 'h'},
        {"version", no_argument, NULL, OPT_VERSION},
        {NULL, 0, NULL, 0},
    };

    optind = 1;
    for (;;) {
        int c = getopt_long(argc, argv, "s:c:t:o:fvqh", opts, NULL);
        if (c == -1) {
            break;
        }
        switch (c) {
        case 's': {
            uint64_t sz = 0;
            if (ecc2_parse_byte_size(optarg, &sz) != 0 || sz == 0 || sz > UINT32_MAX) {
                fprintf(stderr, _("%s: invalid block size: '%s'\n"), exe, optarg);
                return ECC2_ERR_IO;
            }
            block_size = (uint32_t)sz;
            break;
        }
        case 'c':
            if (ecc2_parse_u32(optarg, &bit_count) != 0 || bit_count == 0) {
                fprintf(stderr, _("%s: invalid bit count: '%s'\n"), exe, optarg);
                return ECC2_ERR_IO;
            }
            break;
        case 't':
            if (ecc2_parse_u32(optarg, &threads) != 0) {
                fprintf(stderr, _("%s: invalid thread count: '%s'\n"), exe, optarg);
                return ECC2_ERR_IO;
            }
            break;
        case 'o':
            output_path = optarg;
            break;
        case 'f':
            break;
        case 'v':
            log_more();
            break;
        case 'q':
            quiet = 1;
            log_less();
            break;
        case 'h':
            print_usage(stdout);
            return ECC2_OK;
        case OPT_VERSION:
            print_version();
            return ECC2_OK;
        default:
            print_usage(stderr);
            return ECC2_ERR_IO;
        }
    }

    int rem = argc - optind;
    if (rem != 1) {
        fprintf(stderr, _("%s: create expects exactly one input file\n"), exe);
        return ECC2_ERR_IO;
    }

    ecc2_create_opts copts = {
        .input_path = argv[optind],
        .output_path = output_path,
        .block_size = block_size,
        .bit_count = bit_count,
        .threads = threads,
    };

    ecc2_stats st;
    char errbuf[512] = {0};
    int rc = ecc2_run_create(&copts, &st, errbuf, sizeof(errbuf));
    if (rc != ECC2_OK) {
        fprintf(stderr, "%s: %s\n", exe, errbuf[0] ? errbuf : "create failed");
        ecc2_stats_free(&st);
        return rc;
    }

    if (!quiet) {
        char fsz[32], bsz[32], esz[32];
        double pct = (st.file_size > 0) ? (100.0 * (double)st.ecc2_size / (double)st.file_size)
                                        : 0.0;
        printf(_("Created %s: %llu block%s (%s each, %u bits/block), input %s, parity %s "
                 "(%.3f%%)"),
               st.resolved_output, (unsigned long long)st.total_blocks,
               st.total_blocks == 1 ? "" : "s", ecc2_format_bytes(st.block_size, bsz, sizeof(bsz)),
               st.bit_count, ecc2_format_bytes(st.file_size, fsz, sizeof(fsz)),
               ecc2_format_bytes(st.ecc2_size, esz, sizeof(esz)), pct);
        print_throughput(stdout, st.file_size, st.elapsed_sec);
        putchar('\n');
    }

    ecc2_stats_free(&st);
    return ECC2_OK;
}

static int cmd_verify(const char *exe, int argc, char **argv, int quiet) {
    uint32_t threads = 0;

    static const struct option opts[] = {
        {"threads", required_argument, NULL, 't'},
        {"verbose", no_argument, NULL, 'v'},
        {"quiet", no_argument, NULL, 'q'},
        {"help", no_argument, NULL, 'h'},
        {"version", no_argument, NULL, OPT_VERSION},
        {NULL, 0, NULL, 0},
    };

    optind = 1;
    for (;;) {
        int c = getopt_long(argc, argv, "t:vqh", opts, NULL);
        if (c == -1) {
            break;
        }
        switch (c) {
        case 't':
            if (ecc2_parse_u32(optarg, &threads) != 0) {
                fprintf(stderr, _("%s: invalid thread count: '%s'\n"), exe, optarg);
                return ECC2_ERR_IO;
            }
            break;
        case 'v':
            log_more();
            break;
        case 'q':
            quiet = 1;
            log_less();
            break;
        case 'h':
            print_usage(stdout);
            return ECC2_OK;
        case OPT_VERSION:
            print_version();
            return ECC2_OK;
        default:
            print_usage(stderr);
            return ECC2_ERR_IO;
        }
    }

    int rem = argc - optind;
    if (rem < 1 || rem > 2) {
        fprintf(stderr, _("%s: verify expects <FILE.ecc2> [TARGET_FILE]\n"), exe);
        return ECC2_ERR_IO;
    }

    char *ecc2_alloc = NULL;
    const char *ecc2_path = NULL;
    const char *target_path = NULL;
    resolve_cli_ecc2_arg(argv[optind], rem == 2 ? argv[optind + 1] : NULL, &ecc2_alloc,
                         &ecc2_path, &target_path);

    ecc2_verify_opts vopts = {
        .ecc2_path = ecc2_path,
        .target_path = target_path,
        .threads = threads,
    };

    ecc2_stats st;
    char errbuf[512] = {0};
    int rc = ecc2_run_verify(&vopts, &st, errbuf, sizeof(errbuf));
    free(ecc2_alloc);

    if (rc == ECC2_ERR_IO) {
        fprintf(stderr, "%s: %s\n", exe, errbuf[0] ? errbuf : "verify failed");
        ecc2_stats_free(&st);
        return rc;
    }

    if (!quiet) {
        if (rc == ECC2_OK) {
            printf(_("OK: %s (%llu/%llu blocks intact)"), st.resolved_output,
                   (unsigned long long)st.intact_blocks, (unsigned long long)st.total_blocks);
            print_throughput(stdout, st.file_size, st.elapsed_sec);
            putchar('\n');
        } else if (rc == ECC2_ERR_REPAIRABLE) {
            printf(_("CORRUPTED (repairable): %s — %llu/%llu blocks damaged "
                     "(%llu data bit%s recoverable; run 'ecc2 repair')"),
                   st.resolved_output, (unsigned long long)st.corrupted_blocks,
                   (unsigned long long)st.total_blocks, (unsigned long long)st.data_bits_fixed,
                   st.data_bits_fixed == 1 ? "" : "s");
            print_throughput(stdout, st.file_size, st.elapsed_sec);
            putchar('\n');
        } else {
            printf(_("CORRUPTED (UNREPAIRABLE): %s — %llu/%llu blocks damaged "
                     "(%llu repairable, %llu unrepairable)"),
                   st.resolved_output, (unsigned long long)st.corrupted_blocks,
                   (unsigned long long)st.total_blocks, (unsigned long long)st.repaired_blocks,
                   (unsigned long long)st.unrepairable_blocks);
            print_throughput(stdout, st.file_size, st.elapsed_sec);
            putchar('\n');
        }
    }

    ecc2_stats_free(&st);
    return rc;
}

static int cmd_repair(const char *exe, int argc, char **argv, int quiet) {
    uint32_t threads = 0;
    bool inplace = false;
    bool force = false;

    static const struct option opts[] = {
        {"threads", required_argument, NULL, 't'},
        {"inplace", no_argument, NULL, 'i'},
        {"force", no_argument, NULL, 'f'},
        {"verbose", no_argument, NULL, 'v'},
        {"quiet", no_argument, NULL, 'q'},
        {"help", no_argument, NULL, 'h'},
        {"version", no_argument, NULL, OPT_VERSION},
        {NULL, 0, NULL, 0},
    };

    optind = 1;
    for (;;) {
        int c = getopt_long(argc, argv, "t:ifvqh", opts, NULL);
        if (c == -1) {
            break;
        }
        switch (c) {
        case 't':
            if (ecc2_parse_u32(optarg, &threads) != 0) {
                fprintf(stderr, _("%s: invalid thread count: '%s'\n"), exe, optarg);
                return ECC2_ERR_IO;
            }
            break;
        case 'i':
            inplace = true;
            break;
        case 'f':
            force = true;
            break;
        case 'v':
            log_more();
            break;
        case 'q':
            quiet = 1;
            log_less();
            break;
        case 'h':
            print_usage(stdout);
            return ECC2_OK;
        case OPT_VERSION:
            print_version();
            return ECC2_OK;
        default:
            print_usage(stderr);
            return ECC2_ERR_IO;
        }
    }

    int rem = argc - optind;
    if (rem < 1 || rem > 2) {
        fprintf(stderr, _("%s: repair expects <FILE.ecc2> [TARGET_FILE]\n"), exe);
        return ECC2_ERR_IO;
    }

    char *ecc2_alloc = NULL;
    const char *ecc2_path = NULL;
    const char *target_path = NULL;
    resolve_cli_ecc2_arg(argv[optind], rem == 2 ? argv[optind + 1] : NULL, &ecc2_alloc,
                         &ecc2_path, &target_path);

    ecc2_repair_opts ropts = {
        .ecc2_path = ecc2_path,
        .target_path = target_path,
        .threads = threads,
        .inplace = inplace,
        .force = force,
    };

    ecc2_stats st;
    char errbuf[512] = {0};
    int rc = ecc2_run_repair(&ropts, &st, errbuf, sizeof(errbuf));
    free(ecc2_alloc);

    if (rc == ECC2_ERR_IO) {
        fprintf(stderr, "%s: %s\n", exe, errbuf[0] ? errbuf : "repair failed");
        ecc2_stats_free(&st);
        return rc;
    }

    if (!quiet) {
        if (rc == ECC2_OK) {
            if (st.corrupted_blocks == 0) {
                printf(_("OK: %s is already intact (%llu/%llu blocks), no repair needed"),
                       st.resolved_output, (unsigned long long)st.intact_blocks,
                       (unsigned long long)st.total_blocks);
            } else if (inplace) {
                printf(_("REPAIRED (in-place): %s — %llu block%s fixed (%llu data bit%s)"),
                       st.resolved_output, (unsigned long long)st.repaired_blocks,
                       st.repaired_blocks == 1 ? "" : "s", (unsigned long long)st.data_bits_fixed,
                       st.data_bits_fixed == 1 ? "" : "s");
            } else {
                printf(_("REPAIRED: %s — %llu block%s fixed (%llu data bit%s; backup saved to %s)"),
                       st.resolved_output, (unsigned long long)st.repaired_blocks,
                       st.repaired_blocks == 1 ? "" : "s", (unsigned long long)st.data_bits_fixed,
                       st.data_bits_fixed == 1 ? "" : "s",
                       st.backup_path ? st.backup_path : ".bak");
            }
            print_throughput(stdout, st.file_size, st.elapsed_sec);
            putchar('\n');
        } else {
            if (inplace) {
                printf(_("PARTIAL REPAIR (in-place): %s — %llu block%s repaired, %llu "
                         "unrepairable"),
                       st.resolved_output, (unsigned long long)st.repaired_blocks,
                       st.repaired_blocks == 1 ? "" : "s",
                       (unsigned long long)st.unrepairable_blocks);
            } else {
                printf(_("FAILED: %s — %llu block%s unrepairable (original file left untouched)"),
                       st.resolved_output, (unsigned long long)st.unrepairable_blocks,
                       st.unrepairable_blocks == 1 ? "" : "s");
            }
            print_throughput(stdout, st.file_size, st.elapsed_sec);
            putchar('\n');
        }
    }

    ecc2_stats_free(&st);
    return rc;
}

static int cmd_info(const char *exe, int argc, char **argv, int quiet) {
    static const struct option opts[] = {
        {"verbose", no_argument, NULL, 'v'},
        {"quiet", no_argument, NULL, 'q'},
        {"help", no_argument, NULL, 'h'},
        {"version", no_argument, NULL, OPT_VERSION},
        {NULL, 0, NULL, 0},
    };

    optind = 1;
    for (;;) {
        int c = getopt_long(argc, argv, "vqh", opts, NULL);
        if (c == -1) {
            break;
        }
        switch (c) {
        case 'v':
            log_more();
            break;
        case 'q':
            quiet = 1;
            log_less();
            break;
        case 'h':
            print_usage(stdout);
            return ECC2_OK;
        case OPT_VERSION:
            print_version();
            return ECC2_OK;
        default:
            print_usage(stderr);
            return ECC2_ERR_IO;
        }
    }

    if (argc - optind != 1) {
        fprintf(stderr, _("%s: info expects exactly one .ecc2 file\n"), exe);
        return ECC2_ERR_IO;
    }

    char *ecc2_alloc = NULL;
    const char *ecc2_path = NULL;
    const char *unused_target = NULL;
    resolve_cli_ecc2_arg(argv[optind], NULL, &ecc2_alloc, &ecc2_path, &unused_target);

    ecc2_header hdr;
    uint64_t ecc2_size = 0;
    char errbuf[512] = {0};
    int rc = ecc2_run_info(ecc2_path, &hdr, &ecc2_size, errbuf, sizeof(errbuf));
    if (rc != ECC2_OK) {
        fprintf(stderr, "%s: %s\n", exe, errbuf[0] ? errbuf : "info failed");
        free(ecc2_alloc);
        return rc;
    }

    if (!quiet) {
        char fsz[32], bsz[32], ssz[32], esz[32];
        uint32_t k = hdr.block_size / hdr.subblock_size;
        uint32_t t_sub = hdr.bit_count / k;
        double overhead =
            (hdr.file_size > 0) ? (100.0 * (double)ecc2_size / (double)hdr.file_size) : 0.0;
        printf("ECC2 file:      %s (%s)\n", ecc2_path,
               ecc2_format_bytes(ecc2_size, esz, sizeof(esz)));
        printf("Format version: %u\n", hdr.version);
        printf("Protected file: %s (%llu bytes / %s)\n", hdr.filename ? hdr.filename : "",
               (unsigned long long)hdr.file_size,
               ecc2_format_bytes(hdr.file_size, fsz, sizeof(fsz)));
        printf("Logical block:  %u bytes (%s) = %u x %s interleaved sub-blocks\n", hdr.block_size,
               ecc2_format_bytes(hdr.block_size, bsz, sizeof(bsz)), k,
               ecc2_format_bytes(hdr.subblock_size, ssz, sizeof(ssz)));
        printf("Correction:     %u bits/block (%u bits per 4 KiB sub-block, GF(2^16) poly 0x%x)\n",
               hdr.bit_count, t_sub, hdr.gf_poly);
        printf("Parity size:    %u bytes/block (+8 bytes XXH3-64), %llu blocks, %.3f%% total "
               "overhead\n",
               hdr.ecc_bytes_per_block, (unsigned long long)hdr.block_count, overhead);
    }

    ecc2_header_free(&hdr);
    free(ecc2_alloc);
    return ECC2_OK;
}

int main(int argc, char **argv) {
#ifdef HAVE_BAS_C
    const char *exe = self_exe();
#else
    const char *exe = (argc > 0 && argv[0]) ? ecc2_basename_ptr(argv[0]) : "ecc2";
#endif
    init_i18n(LOCALEDIR);

    int quiet = 0;

    static const struct option global_opts[] = {
        {"verbose", no_argument, NULL, 'v'},
        {"quiet", no_argument, NULL, 'q'},
        {"help", no_argument, NULL, 'h'},
        {"version", no_argument, NULL, OPT_VERSION},
        {NULL, 0, NULL, 0},
    };

    /* Parse leading global options only ('+' stops at subcommand) */
    for (;;) {
        int c = getopt_long(argc, argv, "+vqh", global_opts, NULL);
        if (c == -1) {
            break;
        }
        switch (c) {
        case 'v':
            log_more();
            break;
        case 'q':
            quiet = 1;
            log_less();
            break;
        case 'h':
            print_usage(stdout);
            return ECC2_OK;
        case OPT_VERSION:
            print_version();
            return ECC2_OK;
        default:
            print_usage(stderr);
            return ECC2_ERR_IO;
        }
    }

    if (optind >= argc) {
        print_usage(stderr);
        return ECC2_ERR_IO;
    }

    const char *cmd = argv[optind];
    int sub_argc = argc - optind;
    char **sub_argv = argv + optind;

    if (strcmp(cmd, "create") == 0 || strcmp(cmd, "c") == 0) {
        return cmd_create(exe, sub_argc, sub_argv, quiet);
    }
    if (strcmp(cmd, "verify") == 0 || strcmp(cmd, "v") == 0) {
        return cmd_verify(exe, sub_argc, sub_argv, quiet);
    }
    if (strcmp(cmd, "repair") == 0 || strcmp(cmd, "r") == 0) {
        return cmd_repair(exe, sub_argc, sub_argv, quiet);
    }
    if (strcmp(cmd, "info") == 0 || strcmp(cmd, "i") == 0) {
        return cmd_info(exe, sub_argc, sub_argv, quiet);
    }

    fprintf(stderr, _("%s: unknown command '%s'\n"), exe, cmd);
    print_usage(stderr);
    return ECC2_ERR_IO;
}
