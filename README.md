# ecc2

`ecc2` is a modern, sector-aligned, byte-interleaved **BCH forward error correction (FEC)** command-line tool designed for long-term SD card cold backups, embedded disk images (`.sqxz`, `.img`), bit-rot protection, and localized multi-bit burst corruption recovery.

## Core Features

- **Strict 4 KiB Physical Sector Alignment**: Uses 4096-byte atomic physical sub-blocks; logical block size is always an integer multiple of 4096 bytes (default `64 KiB`), aligning cleanly with filesystem clusters and NAND flash pages.
- **Byte-Interleaved BCH over GF(2^16)**: A `64 KiB` logical block is byte-interleaved across `16 x 4 KiB` sub-blocks (`byte i -> sub-block i % K`). Each sub-block uses `GF(2^16)` (`m = 16`, primitive polynomial `0x1100b`), giving exact `2 * t_sub` bytes of parity per sub-block and strong burst-error resilience.
- **No File Size Limit**: Streaming, block-independent architecture with constant memory footprint from 0-byte / 10 KiB files to 10 TiB images.
- **Single Sidecar File**: Produces a single `<filename>.ecc2` file containing the verified global header, 64-bit XXH3 block fingerprints, and all BCH parity codes—no multi-volume clutter.
- **Multi-Core & Word-Parallel Acceleration**: Slicing-by-4 32-bit/64-bit word-parallel lookup tables paired with a multi-threaded work-stealing pool (`-t 0` auto-detects all CPU cores), plus XXH3-64 fast-path filtering so intact blocks skip BCH decoding during `verify` and `repair`.

## Usage

```bash
# 1. Create parity file (default: 64 KiB block, 64 bits/block, ~0.2% overhead -> file.img.ecc2)
ecc2 create file.img
ecc2 c -s 4096 -c 16 file.img          # 4 KiB blocks, 16 bits/block (~0.78% ECC)
ecc2 c -s 64k -c 128 file.img          # High-durability SD cold backup: 128 bits/64 KiB (~0.39% ECC)

# 2. Verify file integrity (fast XXH3 scan; does not modify original file)
ecc2 verify file.img.ecc2
ecc2 v file.img.ecc2

# 3. Repair corrupted file (keeps damaged original as .bak by default; --inplace supported)
ecc2 repair file.img.ecc2
ecc2 r --inplace file.img.ecc2

# 4. Inspect .ecc2 metadata
ecc2 info file.img.ecc2
```

### Options

| Option | Default | Description |
|--------|---------|-------------|
| `-s, --block-size <BYTES>` | `65536` (`64k`) | Logical block size (supports `k`/`m` suffixes; multiple of `4096`) |
| `-c, --bit-count <BITS>` | `64` | Correctable bits per logical block (multiple of `block_size / 4096`) |
| `-t, --threads <N>` | `0` (auto) | Worker threads (`0` = all available CPU cores) |
| `-o, --output <FILE>` | `<FILE>.ecc2` | Custom `.ecc2` output path (`create` only) |
| `-i, --inplace` | off | Repair file in place without creating a `.bak` backup (`repair` only) |
| `-f, --force` | off | Overwrite an existing `.bak` backup file (`repair` only) |
| `-v, --verbose` | off | Repeat for more verbose logging |
| `-q, --quiet` | off | Suppress non-error output |

### Exit Status

- `0` — Success (file intact / created / repaired)
- `1` — Error (invalid arguments, I/O error, corrupted `.ecc2` header, or file size mismatch)
- `2` — `verify` detected corrupted blocks, all of which are repairable
- `3` — Unrepairable corrupted blocks detected

## Build

```bash
sudo apt install meson ninja-build gcc pkgconf libbas-c-dev asciidoctor
meson setup builddir --buildtype=release
ninja -C builddir
meson test -C builddir
```

## License

Copyright (C) 2026 Lenik <ecc2@bodz.net>

Licensed under **AGPL-3.0-or-later**.
See `LICENSE` for the full text and supplemental project terms.
