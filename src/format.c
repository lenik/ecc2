/*
 * Copyright (C) 2026 Lenik <ecc2@bodz.net>
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64

#include "format.h"
#include "bch.h"
#include "commons.h"
#include "xxh3.h"

#include <stdlib.h>
#include <string.h>

static const uint8_t ECC2_MAGIC[8] = {'E', 'C', 'C', '2', '\r', '\n', 0x1a, '\n'};

static void put_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
}

static void put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

void ecc2_put_le64(uint8_t *p, uint64_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
    p[4] = (uint8_t)((v >> 32) & 0xffu);
    p[5] = (uint8_t)((v >> 40) & 0xffu);
    p[6] = (uint8_t)((v >> 48) & 0xffu);
    p[7] = (uint8_t)((v >> 56) & 0xffu);
}

static uint16_t get_le16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t get_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

uint64_t ecc2_get_le64(const uint8_t *p) {
    return (uint64_t)p[0] | ((uint64_t)p[1] << 8) | ((uint64_t)p[2] << 16) |
           ((uint64_t)p[3] << 24) | ((uint64_t)p[4] << 32) | ((uint64_t)p[5] << 40) |
           ((uint64_t)p[6] << 48) | ((uint64_t)p[7] << 56);
}

static void set_err(char *errbuf, size_t errbuf_len, const char *msg) {
    if (errbuf && errbuf_len > 0) {
        snprintf(errbuf, errbuf_len, "%s", msg);
    }
}

int ecc2_validate_params(uint32_t block_size, uint32_t bit_count, char *errbuf,
                         size_t errbuf_len) {
    if (block_size == 0 || (block_size % ECC2_SUBBLOCK_SIZE) != 0) {
        if (errbuf && errbuf_len > 0) {
            snprintf(errbuf, errbuf_len,
                     "block-size (%u) must be a positive multiple of %u bytes", block_size,
                     ECC2_SUBBLOCK_SIZE);
        }
        return -1;
    }
    if (block_size > ECC2_MAX_BLOCK_SIZE) {
        if (errbuf && errbuf_len > 0) {
            snprintf(errbuf, errbuf_len, "block-size (%u) exceeds maximum %u bytes", block_size,
                     ECC2_MAX_BLOCK_SIZE);
        }
        return -1;
    }
    uint32_t k = block_size / ECC2_SUBBLOCK_SIZE;
    if (bit_count == 0 || (bit_count % k) != 0) {
        if (errbuf && errbuf_len > 0) {
            snprintf(errbuf, errbuf_len,
                     "bit-count (%u) must be a positive multiple of sub-block count %u "
                     "(block-size / %u)",
                     bit_count, k, ECC2_SUBBLOCK_SIZE);
        }
        return -1;
    }
    uint32_t t_sub = bit_count / k;
    if (t_sub > ECC2_MAX_T_SUB) {
        if (errbuf && errbuf_len > 0) {
            snprintf(errbuf, errbuf_len,
                     "per-subblock bit-count (%u) exceeds maximum %u bits per 4 KiB sub-block",
                     t_sub, ECC2_MAX_T_SUB);
        }
        return -1;
    }
    return 0;
}

uint64_t ecc2_header_data_offset(const ecc2_header *hdr) {
    uint64_t padded_name = ((uint64_t)hdr->filename_len + 7u) & ~(uint64_t)7u;
    return ECC2_HEADER_FIXED_SIZE + padded_name;
}

size_t ecc2_header_record_size(const ecc2_header *hdr) {
    return 8u + (size_t)hdr->ecc_bytes_per_block;
}

uint64_t ecc2_header_expected_ecc2_size(const ecc2_header *hdr) {
    return ecc2_header_data_offset(hdr) + hdr->block_count * (uint64_t)ecc2_header_record_size(hdr);
}

static uint64_t compute_header_hash(const uint8_t raw56[56], const char *filename,
                                    uint32_t filename_len) {
    uint8_t stack_buf[56 + 256];
    size_t total = 56u + (size_t)filename_len;
    uint8_t *buf = (total <= sizeof(stack_buf)) ? stack_buf : malloc(total);
    if (!buf) {
        return 0;
    }
    memcpy(buf, raw56, 56u);
    if (filename_len > 0 && filename) {
        memcpy(buf + 56u, filename, filename_len);
    }
    uint64_t h = ecc2_xxh3_64bits(buf, total);
    if (buf != stack_buf) {
        free(buf);
    }
    return h;
}

int ecc2_header_write(FILE *f, const ecc2_header *hdr) {
    if (!f || !hdr) {
        return -1;
    }
    if (hdr->filename_len > ECC2_MAX_FILENAME_LEN) {
        return -1;
    }

    uint8_t raw[ECC2_HEADER_FIXED_SIZE];
    memset(raw, 0, sizeof(raw));

    memcpy(raw + 0, ECC2_MAGIC, 8);
    put_le16(raw + 8, hdr->version);
    put_le16(raw + 10, hdr->flags);
    put_le32(raw + 12, hdr->subblock_size);
    put_le32(raw + 16, hdr->block_size);
    put_le32(raw + 20, hdr->bit_count);
    put_le32(raw + 24, hdr->gf_poly);
    put_le32(raw + 28, hdr->ecc_bytes_per_block);
    ecc2_put_le64(raw + 32, hdr->file_size);
    ecc2_put_le64(raw + 40, hdr->block_count);
    put_le32(raw + 48, hdr->filename_len);
    put_le32(raw + 52, 0u);

    uint64_t h = compute_header_hash(raw, hdr->filename, hdr->filename_len);
    ecc2_put_le64(raw + 56, h);

    if (fwrite(raw, 1, sizeof(raw), f) != sizeof(raw)) {
        return -1;
    }
    if (hdr->filename_len > 0) {
        if (!hdr->filename || fwrite(hdr->filename, 1, hdr->filename_len, f) != hdr->filename_len) {
            return -1;
        }
        uint32_t pad = (8u - (hdr->filename_len & 7u)) & 7u;
        if (pad > 0) {
            static const uint8_t zeros[8] = {0};
            if (fwrite(zeros, 1, pad, f) != pad) {
                return -1;
            }
        }
    }
    return 0;
}

int ecc2_header_read(FILE *f, ecc2_header *hdr, char *errbuf, size_t errbuf_len) {
    if (!f || !hdr) {
        set_err(errbuf, errbuf_len, "internal error: null pointer");
        return -1;
    }
    memset(hdr, 0, sizeof(*hdr));

    uint8_t raw[ECC2_HEADER_FIXED_SIZE];
    if (fread(raw, 1, sizeof(raw), f) != sizeof(raw)) {
        set_err(errbuf, errbuf_len, "truncated or unreadable .ecc2 header");
        return -1;
    }

    if (memcmp(raw, ECC2_MAGIC, 8) != 0) {
        set_err(errbuf, errbuf_len, "not a valid ecc2 file (bad magic)");
        return -1;
    }

    hdr->version = get_le16(raw + 8);
    hdr->flags = get_le16(raw + 10);
    hdr->subblock_size = get_le32(raw + 12);
    hdr->block_size = get_le32(raw + 16);
    hdr->bit_count = get_le32(raw + 20);
    hdr->gf_poly = get_le32(raw + 24);
    hdr->ecc_bytes_per_block = get_le32(raw + 28);
    hdr->file_size = ecc2_get_le64(raw + 32);
    hdr->block_count = ecc2_get_le64(raw + 40);
    hdr->filename_len = get_le32(raw + 48);
    uint32_t reserved = get_le32(raw + 52);
    uint64_t stored_hash = ecc2_get_le64(raw + 56);

    if (hdr->version != ECC2_FORMAT_VERSION) {
        if (errbuf && errbuf_len > 0) {
            snprintf(errbuf, errbuf_len, "unsupported ecc2 format version %u", hdr->version);
        }
        return -1;
    }
    if (hdr->flags != 0 || reserved != 0) {
        set_err(errbuf, errbuf_len, "unsupported ecc2 header flags");
        return -1;
    }
    if (hdr->filename_len > ECC2_MAX_FILENAME_LEN) {
        set_err(errbuf, errbuf_len, "ecc2 header filename length exceeds limit");
        return -1;
    }

    hdr->filename = malloc((size_t)hdr->filename_len + 1u);
    if (!hdr->filename) {
        set_err(errbuf, errbuf_len, "out of memory");
        return -1;
    }
    if (hdr->filename_len > 0) {
        if (fread(hdr->filename, 1, hdr->filename_len, f) != hdr->filename_len) {
            ecc2_header_free(hdr);
            set_err(errbuf, errbuf_len, "truncated .ecc2 filename field");
            return -1;
        }
        uint32_t pad = (8u - (hdr->filename_len & 7u)) & 7u;
        if (pad > 0) {
            uint8_t padbuf[8];
            if (fread(padbuf, 1, pad, f) != pad) {
                ecc2_header_free(hdr);
                set_err(errbuf, errbuf_len, "truncated .ecc2 header padding");
                return -1;
            }
        }
    }
    hdr->filename[hdr->filename_len] = '\0';

    uint64_t calc_hash = compute_header_hash(raw, hdr->filename, hdr->filename_len);
    if (calc_hash != stored_hash) {
        ecc2_header_free(hdr);
        set_err(errbuf, errbuf_len, "corrupted .ecc2 header (checksum mismatch)");
        return -1;
    }

    if (hdr->subblock_size != ECC2_SUBBLOCK_SIZE) {
        ecc2_header_free(hdr);
        set_err(errbuf, errbuf_len, "unsupported sub-block size in .ecc2 header");
        return -1;
    }

    if (ecc2_validate_params(hdr->block_size, hdr->bit_count, errbuf, errbuf_len) != 0) {
        ecc2_header_free(hdr);
        return -1;
    }

    if (hdr->ecc_bytes_per_block != 2u * hdr->bit_count) {
        ecc2_header_free(hdr);
        set_err(errbuf, errbuf_len, "inconsistent ecc_bytes_per_block in .ecc2 header");
        return -1;
    }

    uint64_t expected_blocks =
        (hdr->file_size == 0) ? 0u : ((hdr->file_size - 1u) / hdr->block_size + 1u);
    if (hdr->block_count != expected_blocks) {
        ecc2_header_free(hdr);
        set_err(errbuf, errbuf_len, "inconsistent block_count in .ecc2 header");
        return -1;
    }

    return 0;
}

void ecc2_header_free(ecc2_header *hdr) {
    if (!hdr) {
        return;
    }
    free(hdr->filename);
    hdr->filename = NULL;
    hdr->filename_len = 0;
}

int ecc2_file_has_magic(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        return 0;
    }
    uint8_t buf[8];
    int ok = (fread(buf, 1, 8, f) == 8 && memcmp(buf, ECC2_MAGIC, 8) == 0);
    fclose(f);
    return ok;
}

char *ecc2_resolve_target_path(const char *ecc2_path, const ecc2_header *hdr,
                               const char *explicit_target) {
    if (explicit_target && *explicit_target) {
        return ecc2_str_concat(explicit_target, "");
    }

    /* Primary: strip trailing ".ecc2" suffix */
    if (ecc2_has_suffix(ecc2_path, ECC2_FILE_EXT)) {
        size_t len = strlen(ecc2_path) - strlen(ECC2_FILE_EXT);
        char *stripped = malloc(len + 1u);
        if (!stripped) {
            return NULL;
        }
        memcpy(stripped, ecc2_path, len);
        stripped[len] = '\0';
        if (ecc2_file_exists(stripped) || !hdr || !hdr->filename || !*hdr->filename) {
            return stripped;
        }
        /* Fallback to sibling with header's stored basename */
        char *sibling = ecc2_sibling_path(ecc2_path, hdr->filename);
        if (sibling && ecc2_file_exists(sibling)) {
            free(stripped);
            return sibling;
        }
        free(sibling);
        return stripped;
    }

    if (hdr && hdr->filename && *hdr->filename) {
        return ecc2_sibling_path(ecc2_path, hdr->filename);
    }

    return NULL;
}
