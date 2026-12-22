#!/usr/bin/env bash
set -euo pipefail

ECC2="$1"
TMPDIR=$(mktemp -d)
trap 'rm -rf "$TMPDIR"' EXIT

fail() {
    echo "FAIL: $*" >&2
    exit 1
}

flip_bits() {
    python3 - "$1" "${@:2}" <<'PY'
import sys
path = sys.argv[1]
with open(path, "r+b") as f:
    data = bytearray(f.read())
    for spec in sys.argv[2:]:
        off_s, mask_s = spec.split(":")
        off = int(off_s, 0)
        mask = int(mask_s, 0)
        data[off] ^= mask
    f.seek(0)
    f.write(data)
PY
}

sha_of() {
    sha256sum "$1" | awk '{print $1}'
}

echo "=== 1. Default 64KB / 64 bits create, verify, corrupt, repair (.bak) ==="
IMG="$TMPDIR/disk.img"
python3 - "$IMG" <<'PY'
import os, sys
rng = bytearray(((i * 73 + 19) ^ (i >> 5)) & 0xff for i in range(210000))
with open(sys.argv[1], "wb") as f:
    f.write(rng)
PY
ORIG_SHA=$(sha_of "$IMG")

"$ECC2" create "$IMG"
[ -f "$IMG.ecc2" ] || fail "missing $IMG.ecc2"
"$ECC2" info "$IMG.ecc2"
"$ECC2" verify "$IMG.ecc2"

# Repair on already-intact file must succeed and NOT create .bak
"$ECC2" repair "$IMG.ecc2"
[ ! -e "$IMG.bak" ] || fail "repair on intact file should not create .bak"

# Corrupt block 0 (16-byte burst = 64 bits), block 2 (scattered bits), and partial tail block 3
flip_bits "$IMG" \
    100:0x5a 101:0x5a 102:0x5a 103:0x5a 104:0x5a 105:0x5a 106:0x5a 107:0x5a \
    108:0x5a 109:0x5a 110:0x5a 111:0x5a 112:0x5a 113:0x5a 114:0x5a 115:0x5a \
    132000:0x01 132016:0x02 132032:0x04 132048:0x08 \
    209999:0x81

CORRUPT_SHA=$(sha_of "$IMG")
[ "$CORRUPT_SHA" != "$ORIG_SHA" ] || fail "file was not corrupted"

set +e
"$ECC2" v -t 2 "$IMG.ecc2"
V_RC=$?
set -e
[ "$V_RC" -eq 2 ] || fail "expected verify exit code 2 (repairable), got $V_RC"

# Default repair: fixes file and keeps damaged original as .bak
"$ECC2" r -t 2 "$IMG.ecc2"
[ -f "$IMG.bak" ] || fail "missing backup $IMG.bak"
[ "$(sha_of "$IMG")" = "$ORIG_SHA" ] || fail "repaired file SHA mismatch"
[ "$(sha_of "$IMG.bak")" = "$CORRUPT_SHA" ] || fail ".bak does not match corrupted original"
"$ECC2" v "$IMG.ecc2"

echo "=== 2. Repair --inplace (no .bak created) ==="
rm -f "$IMG.bak"
flip_bits "$IMG" 0:0x80 65535:0x01 200000:0x0f
"$ECC2" r --inplace -t 4 "$IMG.ecc2"
[ ! -e "$IMG.bak" ] || fail "--inplace should not create .bak"
[ "$(sha_of "$IMG")" = "$ORIG_SHA" ] || fail "--inplace repaired SHA mismatch"
"$ECC2" v "$IMG.ecc2"

echo "=== 3. Short form -s 4096 -c 16 & high-durability -s 64k -c 128 ==="
SMALL="$TMPDIR/small.bin"
python3 - "$SMALL" <<'PY'
import sys
with open(sys.argv[1], "wb") as f:
    f.write(bytes(((i * 13 + 7) & 0xff) for i in range(10000)))
PY
SMALL_SHA=$(sha_of "$SMALL")
"$ECC2" c -s 4096 -c 16 "$SMALL"
# Flip 16 bits in block 0 (2 whole bytes inverted!)
flip_bits "$SMALL" 10:0xff 2000:0xff
"$ECC2" r --inplace "$SMALL.ecc2"
[ "$(sha_of "$SMALL")" = "$SMALL_SHA" ] || fail "4k/16 repair mismatch"

HIGH="$TMPDIR/high.img"
cp "$IMG" "$HIGH"
"$ECC2" c -s 64k -c 128 "$HIGH"
# Wipe 16 consecutive bytes completely (128 bits!)
flip_bits "$HIGH" \
    5000:0xff 5001:0xff 5002:0xff 5003:0xff 5004:0xff 5005:0xff 5006:0xff 5007:0xff \
    5008:0xff 5009:0xff 5010:0xff 5011:0xff 5012:0xff 5013:0xff 5014:0xff 5015:0xff
"$ECC2" r --inplace "$HIGH.ecc2"
[ "$(sha_of "$HIGH")" = "$ORIG_SHA" ] || fail "64k/128 16-byte wipe repair mismatch"

echo "=== 4. Unrepairable corruption leaves original untouched in default mode ==="
BAD="$TMPDIR/bad.img"
cp "$IMG" "$BAD"
"$ECC2" c "$BAD"
# Flip 5 bits in the SAME sub-block 0 (offsets 0, 16, 32, 48, 64 -> t_sub=4 exceeded)
flip_bits "$BAD" 0:0x01 16:0x01 32:0x01 48:0x01 64:0x01
BAD_SHA=$(sha_of "$BAD")

set +e
"$ECC2" v "$BAD.ecc2"
V_BAD=$?
"$ECC2" r "$BAD.ecc2"
R_BAD=$?
set -e
[ "$V_BAD" -eq 3 ] || fail "expected verify exit 3 (unrepairable), got $V_BAD"
[ "$R_BAD" -eq 3 ] || fail "expected repair exit 3 (unrepairable), got $R_BAD"
[ "$(sha_of "$BAD")" = "$BAD_SHA" ] || fail "unrepairable default repair modified target"
[ ! -e "$BAD.bak" ] || fail "unrepairable default repair should not create .bak"

echo "=== 5. Empty 0-byte file & 1-byte file ==="
EMPTY="$TMPDIR/empty.bin"
: > "$EMPTY"
"$ECC2" c "$EMPTY"
"$ECC2" v "$EMPTY.ecc2"
"$ECC2" r "$EMPTY.ecc2"

ONE="$TMPDIR/one.bin"
printf 'A' > "$ONE"
"$ECC2" c "$ONE"
flip_bits "$ONE" 0:0x0f
"$ECC2" r --inplace "$ONE.ecc2"
[ "$(cat "$ONE")" = "A" ] || fail "1-byte file repair failed"

echo "=== 6. Corrupt .ecc2 header and size mismatch detection ==="
flip_bits "$SMALL.ecc2" 16:0x01
set +e
"$ECC2" v "$SMALL.ecc2"
HDR_RC=$?
set -e
[ "$HDR_RC" -eq 1 ] || fail "expected exit 1 on corrupt .ecc2 header, got $HDR_RC"

echo "ALL CLI E2E TESTS PASSED"
