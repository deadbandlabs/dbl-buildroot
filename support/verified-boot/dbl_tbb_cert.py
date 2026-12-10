#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 Deadband Inc.
"""TF-A TBB certificates from fixed templates (template v1).

Every certificate is fully determined by its public inputs plus the ECDSA
signature (r || s), with serial, validity, names, extension set and order
fixed. The dbl-tee unitkey TA writes the same bytes. A unit stores only the
signature (dbl-bootid EEPROM) and anyone can rebuild the certificate.

Template v1 (all certs): X.509 v3, serial fixed per type, issuer = subject =
CN (cert_create names), validity 19700101000000Z-99991231235959Z as
GeneralizedTime, subject key = signer key (self-signed, P-256),
ecdsa-with-SHA256, extensions all critical, no SKI/AKI/basicConstraints:
  tkc   NV ctr (2100.1) 0, trusted world PK (2100.302), non-trusted world PK (2100.303)
  cfg   NV ctr 0, HW config hash (2100.203) = zero, FW config hash (2100.204)
  tos-key  NV ctr 0, TOS content cert PK (2100.901)
  nt-key   NV ctr (2100.2) 0, NT content cert PK (2100.1101)
  tos   NV ctr 0, hashes tos-fw (1001), extra1 (1002), extra2 (1003), tos-fw-config (1004)
  nt    NV ctr (2100.2) 0, hashes nt-fw (1201), nt-fw-config (1202)
Hash extensions use DigestInfo SHA-256. Absent image = zero hash, except
tos-fw-extra2 = SHA-256 of empty input (matches cert_create, which hashes
an empty extra2 file).

Usage:
  dbl_tbb_cert.py fip <fip.bin> -k <key.pem> -o <fip>
    re-signs all six certs of a FIP with one P-256 key (W = ROT = key), for
    tests and examples. Units sign with the unitkey TA (dbl-tee sign-cert).
"""

import argparse
import hashlib
import os
import tempfile

from cryptography import x509
from dbl_asn1 import (
    RunError,
    der_int,
    ecdsa_sign,
    ecdsa_verify,
    oid,
    p256_xy,
    pub_point,
    rs_to_sig,
    run,
    seq,
    sig_to_rs,
    spki,
    tlv,
)

TEMPLATE = 1

TBB = "1.3.6.1.4.1.4128.2100."
OID_ECDSA_SHA256 = seq(oid("1.2.840.10045.4.3.2"))
DIGESTINFO_SHA256 = bytes.fromhex("3031300d060960864801650304020105000420")
ZERO32 = bytes(32)
EMPTY_SHA256 = hashlib.sha256(b"").digest()

# type: (serial, CN, NV counter OID)
TYPES = {
    "tkc": (0x01, "Trusted Key Certificate", "1"),
    "cfg": (0x02, "STM32MP config FW Certificate", "1"),
    "tos-key": (0x03, "Trusted OS Firmware Key Certificate", "1"),
    "tos": (0x04, "Trusted OS Firmware Content Certificate", "1"),
    "nt-key": (0x05, "Non-Trusted Firmware Key Certificate", "2"),
    "nt": (0x06, "Non-Trusted Firmware Content Certificate", "2"),
}

# fiptool name of each cert type
FIP_NAMES = {
    "tkc": "trusted-key-cert",
    "cfg": "stm32mp-cfg-cert",
    "tos-key": "tos-fw-key-cert",
    "tos": "tos-fw-cert",
    "nt-key": "nt-fw-key-cert",
    "nt": "nt-fw-cert",
}


def ext(oid_suffix, value):
    return seq(oid(TBB + oid_suffix), tlv(0x01, b"\xff"), tlv(0x04, value))


def name(cn):
    # SET { SEQUENCE { commonName, UTF8String } }
    return seq(tlv(0x31, seq(oid("2.5.4.3"), tlv(0x0C, cn.encode()))))


VALIDITY = seq(tlv(0x18, b"19700101000000Z"), tlv(0x18, b"99991231235959Z"))


def digest_info(h):
    assert len(h) == 32
    return DIGESTINFO_SHA256 + h


def tbs(kind, signer_xy, exts):
    serial, cn, _ = TYPES[kind]
    return seq(
        tlv(0xA0, der_int(2)),
        der_int(serial),
        OID_ECDSA_SHA256,
        name(cn),
        VALIDITY,
        name(cn),
        spki(signer_xy),
        tlv(0xA3, seq(*exts)),
    )


def exts_for(kind, a):
    nv = ext(TYPES[kind][2], der_int(0))
    if kind == "tkc":
        return [nv, ext("302", spki(a["tw"])), ext("303", spki(a["ntw"]))]
    if kind == "cfg":
        return [
            nv,
            ext("203", digest_info(ZERO32)),
            ext("204", digest_info(a["fw_config"])),
        ]
    if kind == "tos-key":
        return [nv, ext("901", spki(a["pk"]))]
    if kind == "nt-key":
        return [nv, ext("1101", spki(a["pk"]))]
    if kind == "tos":
        return [
            nv,
            ext("1001", digest_info(a["tos_fw"])),
            ext("1002", digest_info(a["tos_fw_extra1"])),
            ext("1003", digest_info(a.get("tos_fw_extra2", EMPTY_SHA256))),
            ext("1004", digest_info(ZERO32)),
        ]
    if kind == "nt":
        return [
            nv,
            ext("1201", digest_info(a["nt_fw"])),
            ext("1202", digest_info(ZERO32)),
        ]
    raise SystemExit(f"unknown type {kind}")


def cert(tbs_der, rs):
    return seq(tbs_der, OID_ECDSA_SHA256, tlv(0x03, b"\0" + rs_to_sig(rs)))


def sig_rs(cert_der):
    """r || s (64 bytes) of a DER certificate"""
    return sig_to_rs(x509.load_der_x509_certificate(cert_der).signature, 32)


def verify(cert_der, signer_xy):
    c = x509.load_der_x509_certificate(cert_der)
    return ecdsa_verify(
        c.tbs_certificate_bytes, sig_to_rs(c.signature, 32), pub_point(signer_xy)
    )


def make(kind, signer_xy, args, key):
    """Signed + verified template certificate"""
    t_der = tbs(kind, signer_xy, exts_for(kind, args))
    c = cert(t_der, ecdsa_sign(t_der, key, None, 32))
    if not verify(c, signer_xy):
        raise SystemExit(f"{kind}: signature does not verify")
    return c


def sha256_file(p):
    return hashlib.sha256(open(p, "rb").read()).digest()


def cmd_fip(a):
    signer = p256_xy(a.key)
    with tempfile.TemporaryDirectory() as t:
        u = os.path.join(t, "u")
        os.mkdir(u)
        run("fiptool", "unpack", "--out", u, a.fip)
        h = lambda n: sha256_file(os.path.join(u, n + ".bin"))
        extra2 = (
            h("tos-fw-extra2")
            if os.path.exists(os.path.join(u, "tos-fw-extra2.bin"))
            else EMPTY_SHA256
        )
        args = {
            "tkc": {"tw": signer, "ntw": signer},
            "cfg": {"fw_config": h("fw-config")},
            "tos-key": {"pk": signer},
            "nt-key": {"pk": signer},
            "tos": {
                "tos_fw": h("tos-fw"),
                "tos_fw_extra1": h("tos-fw-extra1"),
                "tos_fw_extra2": extra2,
            },
            "nt": {"nt_fw": h("nt-fw")},
        }
        upd = []
        for kind, aa in args.items():
            c = make(kind, signer, aa, a.key)
            p = os.path.join(t, kind + ".der")
            open(p, "wb").write(c)
            upd += ["--" + FIP_NAMES[kind], p]
            print(f"{FIP_NAMES[kind]}: {len(c)} B, sig {sig_rs(c).hex()[:16]}...")
        run("fiptool", "update", *upd, "--out", a.output, a.fip)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("fip")
    p.add_argument("fip")
    p.add_argument("-k", "--key", required=True)
    p.add_argument("-o", "--output", required=True)
    a = ap.parse_args()
    try:
        cmd_fip(a)
    except RunError as e:
        raise SystemExit(f"dbl_tbb_cert: {e}")


if __name__ == "__main__":
    main()
