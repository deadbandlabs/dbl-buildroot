# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 Deadband Inc.
#
# sha256 for sources pinned past the Buildroot release, keyed by download filename
# Used by `make nix-lock` only (buildroot.nix extraSha256Hashes)
# Plain `make` skips hash checks for custom versions
{
  # Kernel + toolchain headers
  # https://cdn.kernel.org/pub/linux/kernel/v6.x/sha256sums.asc
  "linux-6.12.121.tar.xz" = "7b2d2012e6ec4014dd5c4762100e110bc48ee03852ca687afde8a21e85d62608";

  # U-Boot (as buildroot 2026.08 uboot.hash)
  "u-boot-2026.07.tar.bz2" = "78e8bfc382fe388f9b55aa1daf8c563522a037779b5d4c349d1415e381f1243e";

  # TF-A, GitHub archive of v2.16.0 (87cc23006627)
  "arm-trusted-firmware-v2.16.0.tar.gz" =
    "c6b64929bc41877f657699f054cb3ead81c546a1221b691e448e506665eec9dd";

  # OP-TEE, GitHub archives of 4.11.0 (optee_os f54190f22611, optee_client da81fb7b3078)
  "optee-os-4.11.0.tar.gz" = "e357633822c5382adbbb3c62781eb362afd8260599a5ce158a243ead74beee8e";
  "optee-client-4.11.0.tar.gz" = "64fda6c814fa527d3d8badb3340a70dbc1c914377826e0c43eb1e8f778e72082";

  # mbedTLS for TF-A TBB (package/dbl-tf-a-mbedtls/dbl-tf-a-mbedtls.hash)
  "mbedtls-3.6.7.tar.bz2" = "a7e8bcbec0e6f761b4af24f25677626b35f762f68eef79c08677a363212d11f6";

  # DTC for TF-A libfdt (package/dbl-tf-a-dtc/dbl-tf-a-dtc.hash)
  "dtc-1.8.1.tar.xz" = "23526015a6f1550e0541a53fe7acea1b5a11e3697cdf3a3bdc076abc38f6045d";
}
