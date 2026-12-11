#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 Deadband Inc.
"""DBL release manifest: image hashes the unitkey TA signs for.

Layout (package/dbl-tee/src/ta/dbl_include/dbl_tee.h, struct dbl_manifest),
little endian, 364 bytes, then RSA-3072 PKCS#1 v1.5 SHA-256 signature
(384 bytes) = blob (748 bytes).

Usage:
  dbl_manifest.py make --bl2 <tf-a.stm32> --fip <fip.bin> --service-fip <fip>
                  [--version N] [--factory] [--release-id ID] -o manifest.bin
  dbl_manifest.py sign manifest.bin -k <key> [-N engine] -o manifest.blob
  dbl_manifest.py verify manifest.blob --cert <crt>...
  dbl_manifest.py show <manifest.bin | manifest.blob>

  --bl2: STM32 image (header v2). Payload = bytes after the 512-byte
         header, image_length long. --version defaults to header
         image_version.
  FIP hashes: tos-fw, tos-fw-extra1, tos-fw-extra2 (SHA-256 of empty input
  if absent), nt-fw. fw-config must be the same in both FIPs.
  sign: key = PEM file, or with -N an engine key ID (pkcs11: URI).
"""

import argparse
import hashlib
import os
import struct
import sys
import tempfile

import stm32_sign
from cryptography import x509
from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric import padding
from dbl_asn1 import RunError, openssl_sign, run

MAGIC = b"DBLM"
FORMAT = 1
FLAG_FACTORY = 1
SIG_SIZE = 384
FIP_ENTRIES = ("tos-fw", "tos-fw-extra1", "tos-fw-extra2", "nt-fw")
KINDS = ("stock", "service")
EMPTY = hashlib.sha256(b"").digest()
# struct dbl_manifest: magic, format, flags, pad, bl2_version, bl2, fw_config,
# 4 stock + 4 service FIP hashes, release_id
LAYOUT = struct.Struct("<4sBB2xI32s32s" + "32s" * 8 + "32s")
SIZE = LAYOUT.size


def die(msg):
    sys.exit(f"dbl_manifest: {msg}")


def bl2_info(path):
    img = open(path, "rb").read()
    try:
        hdr = stm32_sign.parse_header(img)
    except stm32_sign.CheckError as e:
        die(f"{path}: {e}")
    start = stm32_sign.BASE_LEN + hdr["extlen"]
    payload = img[start : start + hdr["length"]]
    if len(payload) != hdr["length"]:
        die(f"{path}: truncated payload")
    return hashlib.sha256(payload).digest(), hdr["version"]


def fip_hashes(fip):
    with tempfile.TemporaryDirectory() as t:
        run("fiptool", "unpack", "--out", t, fip)
        h = {}
        for e in FIP_ENTRIES + ("fw-config",):
            p = os.path.join(t, e + ".bin")
            if os.path.exists(p):
                h[e] = hashlib.sha256(open(p, "rb").read()).digest()
            elif e == "tos-fw-extra2":
                h[e] = EMPTY
            else:
                die(f"{fip}: no {e}")
    return h


def make(a):
    bl2, hdr_version = bl2_info(a.bl2)
    stock, service = fip_hashes(a.fip), fip_hashes(a.service_fip)
    if stock["fw-config"] != service["fw-config"]:
        die("fw-config differs between the stock and service FIP")
    rid = a.release_id.encode()
    if len(rid) > 32:
        die("release id longer than 32 bytes")
    m = LAYOUT.pack(
        MAGIC,
        FORMAT,
        FLAG_FACTORY if a.factory else 0,
        hdr_version if a.version is None else a.version,
        bl2,
        stock["fw-config"],
        *(f[e] for f in (stock, service) for e in FIP_ENTRIES),
        rid,
    )
    open(a.output, "wb").write(m)


def parse(b):
    if len(b) < SIZE:
        die("not a format 1 manifest")
    magic, fmt, flags, version, bl2, fw_config, *fips, rid = LAYOUT.unpack_from(b)
    if magic != MAGIC or fmt != FORMAT:
        die("not a format 1 manifest")
    o = {"flags": flags, "bl2_version": version, "bl2": bl2, "fw_config": fw_config}
    for i, kind in enumerate(KINDS):
        o[kind] = dict(zip(FIP_ENTRIES, fips[4 * i : 4 * i + 4]))
    o["release_id"] = rid.rstrip(b"\0").decode(errors="replace")
    return o


def sign(a):
    m = open(a.manifest, "rb").read()
    parse(m)
    if len(m) != SIZE:
        die(f"{a.manifest}: {len(m)} bytes, want {SIZE}")
    sig = openssl_sign(m, a.key, a.engine, "sha256")
    if len(sig) != SIG_SIZE:
        die(f"signature is {len(sig)} bytes, want {SIG_SIZE} (RSA-3072 key?)")
    open(a.output, "wb").write(m + sig)


def verify_blob(blob, certs):
    """First cert in certs whose RSA key signed blob (PKCS#1 v1.5 SHA-256), else None"""
    if len(blob) != SIZE + SIG_SIZE:
        return None
    for c in certs:
        pub = x509.load_pem_x509_certificate(open(c, "rb").read()).public_key()
        try:
            pub.verify(blob[SIZE:], blob[:SIZE], padding.PKCS1v15(), hashes.SHA256())
            return c
        except (InvalidSignature, TypeError, ValueError):
            continue
    return None


def verify(a):
    blob = open(a.blob, "rb").read()
    parse(blob)
    c = verify_blob(blob, a.cert)
    if not c:
        die("signature does not verify with any given cert")
    print(f"OK {a.blob} (signed by {os.path.basename(c)})")


def show(a):
    b = open(a.file, "rb").read()
    o = parse(b)
    print(f"release_id   {o['release_id']}")
    print(
        f"flags        0x{o['flags']:02x}{' (factory)' if o['flags'] & FLAG_FACTORY else ''}"
    )
    print(f"bl2_version  {o['bl2_version']}")
    print(f"bl2          {o['bl2'].hex()}")
    print(f"fw_config    {o['fw_config'].hex()}")
    for k in ("stock", "service"):
        for e in FIP_ENTRIES:
            print(f"{k:8} {e:14} {o[k][e].hex()}")
    print(f"hash         {hashlib.sha256(b[:SIZE]).hexdigest()}")
    print(f"signed       {'yes' if len(b) == SIZE + SIG_SIZE else 'no'}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("make")
    p.add_argument("--bl2", required=True)
    p.add_argument("--fip", required=True)
    p.add_argument("--service-fip", required=True)
    p.add_argument("--version", type=int)
    p.add_argument("--factory", action="store_true")
    p.add_argument("--release-id", default="")
    p.add_argument("-o", "--output", required=True)
    p = sub.add_parser("sign")
    p.add_argument("manifest")
    p.add_argument("-k", "--key", required=True)
    p.add_argument("-N", "--engine")
    p.add_argument("-o", "--output", required=True)
    p = sub.add_parser("verify")
    p.add_argument("blob")
    p.add_argument("--cert", nargs="+", required=True)
    p = sub.add_parser("show")
    p.add_argument("file")
    a = ap.parse_args()
    try:
        {"make": make, "sign": sign, "verify": verify, "show": show}[a.cmd](a)
    except RunError as e:
        die(e)


if __name__ == "__main__":
    main()
