#!/usr/bin/env sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 Deadband Inc.
#
# Writes board/myc-yf135/dbl-bootid-example.bin as a reference dbl-bootid
# EEPROM image (layout v2) for testing host tools. Signed only with the public
# test keys, one TBB key covering every unit key (all 8 slots, W_s, W_c)
#
#   fsbl, fsbl-prev   build FSBL signed with the test key (image_version 1, 0)
#   unit, set         template v1 certificate signatures for the build's FIPs
#                     and images/manifest.blob (set-prev = copy of set)
#   deviceid          test DeviceID CA signature for a random P-384 test key
# Signatures differ on every run: rerun only after a layout change.
#
# USAGE: dbl-bootid-example.sh <images>
#   <images>: images/ dir of a verified-boot build (FSBL, fip.bin,
#   fip-programmer.bin, manifest.blob); fiptool in PATH
# /ENDUSAGE
set -eu

usage() {
  sed -n '/^# \/ENDUSAGE/q; /^# USAGE:/,$s/^# \{0,1\}//p' "$0" >&2
  exit 2
}

[ "$#" -eq 1 ] || usage
images=$1
repo=$(cd "$(dirname "$0")/../.." && pwd)
vb=$repo/support/verified-boot
keys=$repo/board/myc-yf135/insecure-test-key
key=$keys/insecure-tbb-key.pem
tmp=$(mktemp -d)
trap 'rm -rf "${tmp:?}"' EXIT

openssl pkey -in "$key" -pubout -out "$tmp/pub.pem"
fsbl=$(find "$images" -maxdepth 1 -name 'tf-a-*-tf-a.stm32' -print -quit)
for v in 0 1; do
  python3 "$vb/stm32_sign.py" sign -k "$key" -v "$v" \
    -p "$tmp/pub.pem" "$tmp/pub.pem" "$tmp/pub.pem" "$tmp/pub.pem" \
    "$tmp/pub.pem" "$tmp/pub.pem" "$tmp/pub.pem" "$tmp/pub.pem" \
    "$fsbl" "$tmp/fsbl-v$v.stm32"
done

# Certificates as the unitkey TA writes them, names per dbl_rescue.py
mkdir "$tmp/c" "$tmp/stock" "$tmp/service"
for k in stock service; do
  f=$images/fip.bin
  [ "$k" = stock ] || f=$images/fip-programmer.bin
  python3 "$vb/dbl_tbb_cert.py" fip "$f" -k "$key" -o "$tmp/fip-$k.bin" >/dev/null
  fiptool unpack --out "$tmp/$k" "$tmp/fip-$k.bin" >/dev/null
  for c in tkc:trusted-key-cert tos-key:tos-fw-key-cert nt-key:nt-fw-key-cert \
    tos:tos-fw-cert nt:nt-fw-cert; do
    cp "$tmp/$k/${c#*:}.bin" "$tmp/c/${c%%:*}-$k.der"
  done
done
cp "$tmp/stock/stm32mp-cfg-cert.bin" "$tmp/c/cfg.der"
python3 "$vb/dbl_rescue.py" unit "$tmp/c" -o "$tmp/unit.bin"
python3 "$vb/dbl_rescue.py" set "$tmp/c" "$images/manifest.blob" -o "$tmp/set.bin"

# Random P-384 test DeviceID key, public point only
d_pubkey=$(openssl ecparam -name secp384r1 -genkey -noout 2>/dev/null |
  openssl pkey -pubout -outform DER | tail -c 97 | xxd -p | tr -d '\n')
python3 "$vb/dbl_deviceid.py" issue "$keys/insecure-deviceid-ca.crt" \
  "$keys/insecure-deviceid-ca.key" "$d_pubkey" TEST-0000 -o "$tmp/deviceid.bin"

python3 "$repo/board/myc-yf135/dbl-bootid.py" pack "$repo/board/myc-yf135/dbl-bootid.toml" \
  "$repo/board/myc-yf135/dbl-bootid-example.bin" \
  unit="$tmp/unit.bin" \
  deviceid="$tmp/deviceid.bin" \
  fsbl="$tmp/fsbl-v1.stm32" \
  set="$tmp/set.bin" \
  set-prev="$tmp/set.bin" \
  fsbl-prev="$tmp/fsbl-v0.stm32"
