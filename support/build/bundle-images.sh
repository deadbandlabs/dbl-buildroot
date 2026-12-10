#!/usr/bin/env sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 Deadband Inc.
#
# Bundle programmer artifacts into a variant's images/ directory and write a
# self-contained flashlayout.tsv whose binary paths resolve relative to that
# directory.
#
# With a host bin dir (verified boot: mkimage, fiptool, python3), also writes
# consent.tsv (FSBL + programmer FIP loaded to RAM only), consent.scr
# (consent session script, board/myc-yf135/uboot-env-consent.txt) and
# manifest.blob (release manifest signed with the test key,
# written to the pad partition, sign-release replaces it)
#
# Used by both the make and nix builds.
#
# USAGE: bundle-images.sh <variant_images_dir> <programmer_images_dir> <src_tsv> [<host_bin>]
# /ENDUSAGE
set -eu

usage() {
  sed -n '/^# \/ENDUSAGE/q; /^# USAGE:/,$s/^# \{0,1\}//p' "$0" >&2
  exit 2
}

[ "$#" -eq 3 ] || [ "$#" -eq 4 ] || usage

variant_images=$1
programmer_images=$2
src_tsv=$3
host_bin=${4:-}
repo=$(cd "$(dirname "$0")/../.." && pwd)

prog_stm32=$(find "$programmer_images" -maxdepth 1 -name 'tf-a-*.stm32' -print -quit 2>/dev/null)
if [ -z "$prog_stm32" ]; then
  echo "bundle-images: no tf-a-*.stm32 in $programmer_images" >&2
  exit 1
fi
if [ ! -f "$programmer_images/fip.bin" ]; then
  echo "bundle-images: missing $programmer_images/fip.bin" >&2
  exit 1
fi

cp "$prog_stm32" "$variant_images/tf-a-programmer.stm32"
cp "$programmer_images/fip.bin" "$variant_images/fip-programmer.bin"

sed -E \
  -e 's|\.\./\.\./output/programmer/images/tf-a-[^[:space:]]*\.stm32|tf-a-programmer.stm32|g' \
  -e 's|\.\./\.\./output/programmer/images/fip\.bin|fip-programmer.bin|g' \
  -e 's|\.\./\.\./output/latest/images/||g' \
  "$src_tsv" >"$variant_images/flashlayout.tsv"

if [ -n "$host_bin" ]; then
  if ! awk -F'\t' -v OFS='\t' '
    /^#Opt/ { print; next }
    /^#/ || NF < 7 || $5 != "none" { next }
    { print; n++ }
    END { exit n != 2 }
  ' "$variant_images/flashlayout.tsv" >"$variant_images/consent.tsv"; then
    echo "bundle-images: consent.tsv requires RAM rows from flashlayout.tsv" >&2
    exit 1
  fi
  # Script body runs before U-Boot boots the factory rootfs (bootcmd)
  printf 'echo "consent: session script"\n' >"$variant_images/consent.cmd"
  "$host_bin/mkimage" -q -A arm -T script -C none -n consent \
    -d "$variant_images/consent.cmd" "$variant_images/consent.scr"
  rm "$variant_images/consent.cmd"

  # Test-key manifest for the pad partition (dbl-provision)
  bl2=$(find "$variant_images" -maxdepth 1 -name 'tf-a-*-tf-a.stm32' -print -quit)
  key=$repo/board/myc-yf135/insecure-test-key/insecure-test-key.key
  PATH=$host_bin:$PATH "$host_bin/python3" "$repo/support/verified-boot/dbl_manifest.py" make \
    --bl2 "$bl2" --fip "$variant_images/fip.bin" \
    --service-fip "$variant_images/fip-programmer.bin" --release-id build \
    -o "$variant_images/manifest.bin"
  PATH=$host_bin:$PATH "$host_bin/python3" "$repo/support/verified-boot/dbl_manifest.py" sign \
    "$variant_images/manifest.bin" -k "$key" -o "$variant_images/manifest.blob"
  rm "$variant_images/manifest.bin"
  if ! awk -F'\t' -v OFS='\t' '$3 == "pad" { $1 = "P"; $7 = "manifest.blob"; n++ } { print } END { exit n != 1 }' \
    "$variant_images/flashlayout.tsv" >"$variant_images/flashlayout.tmp"; then
    echo "bundle-images: no pad row for manifest.blob" >&2
    exit 1
  fi
  mv "$variant_images/flashlayout.tmp" "$variant_images/flashlayout.tsv"
fi
