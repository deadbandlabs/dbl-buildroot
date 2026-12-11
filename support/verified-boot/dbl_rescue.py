#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 Deadband Inc.
"""dbl-bootid EEPROM (layout v2) <-> unit TF-A certificates.

Packs the unit's certificate signatures into the EEPROM slots
(board/myc-yf135/dbl-bootid.toml). Rebuilds a bootable FSBL + FIP from
the EEPROM and a published DBL release, with no other data from the unit.

Usage:
  dbl_rescue.py unit  CERTDIR -o unit.bin
  dbl_rescue.py set   CERTDIR MANIFEST.blob -o set.bin
  dbl_rescue.py fip   EEPROM.bin RELEASE.fip MANIFEST.blob [--set prev] [--kind stock|service] -o fip.bin
  dbl_rescue.py fsbl  EEPROM.bin BL2.stm32 [--set prev] -o fsbl.stm32
  dbl_rescue.py loader EEPROM.bin IMAGES [--set prev] -o OUTDIR

  CERTDIR: DER certificates from `dbl-tee sign-cert` named
    tos-key-stock.der nt-key-stock.der tos-key-service.der nt-key-service.der
    (unit) / tkc-stock.der tkc-service.der cfg.der tos-stock.der nt-stock.der
    tos-service.der nt-service.der (set). Each checked against its
    template before packing.
  EEPROM.bin: full 4 KiB image (I2C read), or 0x100-0xfff (dbl-bootid
    dump, recovery pack), parent area padded 0xff.
  fip: release FIP images + rebuilt certificates, checks image hashes
    against the manifest and every certificate signature.
  fsbl: header from EEPROM + payload of published BL2, checks the header
    signature (stm32_sign.py).
  loader: unit DFU consent loader from release IMAGES (bundle-images.sh
    names: tf-a-programmer.stm32, fip-programmer.bin, manifest.blob,
    consent.scr). OUTDIR with tf-a-consent.stm32 (fsbl), fip-consent.bin
    (fip --kind service), consent.tsv, consent.scr:
    flash-dfu.sh OUTDIR/consent.tsv OUTDIR/consent.scr
"""

import argparse
import hashlib
import os
import shutil
import sys
import tempfile
import tomllib

import dbl_manifest as man
import dbl_tbb_cert as tbb
import stm32_sign
from cryptography import x509
from cryptography.hazmat.primitives import serialization
from dbl_asn1 import RunError, point_xy, run

HERE = os.path.dirname(os.path.abspath(__file__))
LAYOUT = os.path.join(HERE, "..", "..", "board", "myc-yf135", "dbl-bootid.toml")

KINDS = ("stock", "service")
UNIT_CERTS = ["tos-key-stock", "nt-key-stock", "tos-key-service", "nt-key-service"]
SET_CERTS = [
    "tkc-stock",
    "tkc-service",
    "cfg-stock",
    "tos-stock",
    "nt-stock",
    "tos-service",
    "nt-service",
]
FSBL_HDR = 512
EEPROM_SIZE = 0x1000
# dbl-bootid dump skips the parent area
PARENT_SIZE = 0x100
CONSENT_TSV = (
    "#Opt\tId\tName\tType\tIP\tOffset\tBinary\n"
    "-\t0x01\tfsbl-boot\tBinary\tnone\t0x0\ttf-a-consent.stm32\n"
    "-\t0x03\tfip-boot\tFIP\tnone\t0x0\tfip-consent.bin\n"
)


def die(msg):
    sys.exit(f"dbl_rescue: {msg}")


def slots():
    lay = tomllib.load(open(LAYOUT, "rb"))
    if lay["eeprom"]["layout_version"] != 2:
        die("layout version is not 2")
    return {s["name"]: (s["offset"], s["size"]) for s in lay["slot"]}


def read_eeprom(path):
    img = open(path, "rb").read()
    if len(img) == EEPROM_SIZE - PARENT_SIZE:
        img = b"\xff" * PARENT_SIZE + img
    if len(img) != EEPROM_SIZE:
        die(f"{path}: {len(img)} bytes, want EEPROM image or dbl-bootid dump")
    return img


def slot(img, name):
    off, size = slots()[name]
    return img[off : off + size]


def manifest(path):
    blob = open(path, "rb").read()
    o = man.parse(blob)
    o["hash"] = hashlib.sha256(blob[: man.SIZE]).digest()
    return o


def ext_key_xy(der, suffix):
    """X || Y of the key in TBBR extension 2100.<suffix> of DER cert der"""
    c = x509.load_der_x509_certificate(der)
    try:
        e = c.extensions.get_extension_for_oid(x509.ObjectIdentifier(tbb.TBB + suffix))
    except x509.ExtensionNotFound:
        die(f"certificate has no extension {suffix}")
    return point_xy(serialization.load_der_public_key(e.value.value))


# Template inputs per certificate: (template type, signer, inputs)
def inputs(name, w, slot_xy, m):
    kind = "service" if name.endswith("service") else "stock"
    W = w[KINDS.index(kind)]
    f = m[kind] if m else None
    if name.startswith("tkc"):
        return "tkc", slot_xy, {"tw": W, "ntw": W}
    if name.startswith("cfg"):
        return "cfg", slot_xy, {"fw_config": m["fw_config"]}
    if name.startswith("tos-key"):
        return "tos-key", W, {"pk": W}
    if name.startswith("nt-key"):
        return "nt-key", W, {"pk": W}
    if name.startswith("tos"):
        return (
            "tos",
            W,
            {
                "tos_fw": f["tos-fw"],
                "tos_fw_extra1": f["tos-fw-extra1"],
                "tos_fw_extra2": f["tos-fw-extra2"],
            },
        )
    return "nt", W, {"nt_fw": f["nt-fw"]}


def build(name, w, slot_xy, m, rs):
    t, signer, a = inputs(name, w, slot_xy, m)
    der = tbb.cert(tbb.tbs(t, signer, tbb.exts_for(t, a)), rs)
    if not tbb.verify(der, signer):
        die(f"{name}: signature does not verify")
    return der


def load_certs(d, names):
    return {n: open(os.path.join(d, n + ".der"), "rb").read() for n in names}


def worlds_from(certs):
    """W_s, W_c from key certs ext 901 (content cert key)"""
    return [ext_key_xy(certs[f"tos-key-{k}"], "901") for k in KINDS]


def cmd_unit(a):
    certs = load_certs(a.certdir, UNIT_CERTS)
    w = worlds_from(certs)
    out = w[0] + w[1]
    for n in UNIT_CERTS:
        rs = tbb.sig_rs(certs[n])
        if build(n, w, None, None, rs) != certs[n]:
            die(f"{n}: not a template v1 certificate")
        out += rs
    open(a.output, "wb").write(out)


def cmd_set(a):
    certs = load_certs(a.certdir, SET_CERTS)
    m = manifest(a.manifest)
    w = [ext_key_xy(certs[f"tkc-{k}"], "302") for k in KINDS]
    slot_xy = point_xy(x509.load_der_x509_certificate(certs["tkc-stock"]).public_key())
    out = m["hash"]
    for n in SET_CERTS:
        rs = tbb.sig_rs(certs[n])
        if build(n, w, slot_xy, m, rs) != certs[n]:
            die(f"{n}: not a template v1 certificate for this manifest")
        out += rs
    open(a.output, "wb").write(out)


def fsbl_slot_xy(hdr):
    if hdr[:4] != stm32_sign.MAGIC:
        die("fsbl slot empty")
    return stm32_sign.signer_xy(hdr)


def cmd_fip(a):
    fip(read_eeprom(a.eeprom), a.fip, a.manifest, a.set, a.kind, a.output)


def fip(img, fip_in, manifest_in, set_, kind, output):
    names = ("fsbl", "set") if set_ == "cur" else ("fsbl-prev", "set-prev")
    hdr, sigs, unit = slot(img, names[0]), slot(img, names[1]), slot(img, "unit")
    m = manifest(manifest_in)
    if sigs[:32] != m["hash"]:
        die(f"{names[1]} is for another release (manifest {sigs[:32].hex()[:16]})")
    w = [unit[0:64], unit[64:128]]
    slot_xy = fsbl_slot_xy(hdr)
    rs = {n: unit[128 + 64 * i : 192 + 64 * i] for i, n in enumerate(UNIT_CERTS)}
    rs.update({n: sigs[32 + 64 * i : 96 + 64 * i] for i, n in enumerate(SET_CERTS)})
    with tempfile.TemporaryDirectory() as t:
        u = os.path.join(t, "u")
        os.mkdir(u)
        run("fiptool", "unpack", "--out", u, fip_in)
        # Release FIP images must match the manifest
        h = lambda n: hashlib.sha256(
            open(os.path.join(u, n + ".bin"), "rb").read()
        ).digest()
        for e in ("tos-fw", "tos-fw-extra1", "nt-fw"):
            if h(e) != m[kind][e]:
                die(f"{fip_in}: {e} differs from the manifest ({kind})")
        if h("fw-config") != m["fw_config"]:
            die(f"{fip_in}: fw-config differs from the manifest")
        upd = []
        for n, fip_name in (
            (f"tkc-{kind}", "trusted-key-cert"),
            ("cfg-stock", "stm32mp-cfg-cert"),
            (f"tos-key-{kind}", "tos-fw-key-cert"),
            (f"nt-key-{kind}", "nt-fw-key-cert"),
            (f"tos-{kind}", "tos-fw-cert"),
            (f"nt-{kind}", "nt-fw-cert"),
        ):
            p = os.path.join(t, n + ".der")
            open(p, "wb").write(build(n, w, slot_xy, m, rs[n]))
            upd += ["--" + fip_name, p]
        run("fiptool", "update", *upd, "--out", output, fip_in)


def cmd_fsbl(a):
    fsbl(read_eeprom(a.eeprom), a.bl2, a.set, a.output)


def fsbl(img, bl2_in, set_, output):
    hdr = slot(img, "fsbl" if set_ == "cur" else "fsbl-prev")[:FSBL_HDR]
    fsbl_slot_xy(hdr)
    bl2 = open(bl2_in, "rb").read()
    n = stm32_sign.parse_header(hdr)["length"]
    payload = bl2[FSBL_HDR:].ljust(n, b"\0")[:n]
    if len(bl2) - FSBL_HDR > n and any(bl2[FSBL_HDR + n :]):
        die(f"{bl2_in}: payload longer than the header's image_length")
    try:
        stm32_sign.check(hdr + payload)
    except stm32_sign.CheckError as e:
        die(f"rebuilt FSBL does not verify (not the unit's BL2 build?): {e}")
    open(output, "wb").write(hdr + payload)


def cmd_loader(a):
    img = read_eeprom(a.eeprom)
    src = lambda n: os.path.join(a.images, n)
    os.makedirs(a.output, exist_ok=True)
    out = lambda n: os.path.join(a.output, n)
    fsbl(img, src("tf-a-programmer.stm32"), a.set, out("tf-a-consent.stm32"))
    fip(
        img,
        src("fip-programmer.bin"),
        src("manifest.blob"),
        a.set,
        "service",
        out("fip-consent.bin"),
    )
    shutil.copyfile(src("consent.scr"), out("consent.scr"))
    open(out("consent.tsv"), "w").write(CONSENT_TSV)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("unit")
    p.add_argument("certdir")
    p.add_argument("-o", "--output", required=True)
    p = sub.add_parser("set")
    p.add_argument("certdir")
    p.add_argument("manifest")
    p.add_argument("-o", "--output", required=True)
    p = sub.add_parser("fip")
    p.add_argument("eeprom")
    p.add_argument("fip")
    p.add_argument("manifest")
    p.add_argument("--set", choices=("cur", "prev"), default="cur")
    p.add_argument("--kind", choices=KINDS, default="stock")
    p.add_argument("-o", "--output", required=True)
    p = sub.add_parser("fsbl")
    p.add_argument("eeprom")
    p.add_argument("bl2")
    p.add_argument("--set", choices=("cur", "prev"), default="cur")
    p.add_argument("-o", "--output", required=True)
    p = sub.add_parser("loader")
    p.add_argument("eeprom")
    p.add_argument("images")
    p.add_argument("--set", choices=("cur", "prev"), default="cur")
    p.add_argument("-o", "--output", required=True)
    a = ap.parse_args()
    cmds = {
        "unit": cmd_unit,
        "set": cmd_set,
        "fip": cmd_fip,
        "fsbl": cmd_fsbl,
        "loader": cmd_loader,
    }
    try:
        cmds[a.cmd](a)
    except (RunError, stm32_sign.CheckError) as e:
        die(e)


if __name__ == "__main__":
    main()
