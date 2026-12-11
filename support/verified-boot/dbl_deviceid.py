#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 Deadband Inc.
"""DeviceID certificates, fixed template v1, and attestation checks.

The DeviceID TA (dbl_tee.h) holds a P-384 key per chip and signs
SHA-384("dbl-attest-v1" || nonce). A CA (P-384, e.g. HSM slot 05) certifies
the key. The certificate is fully determined by CA certificate, unit public
key, serial (8 bytes), CN (1-24 printable ASCII) and the CA signature.
dbl-bootid "deviceid" slot stores serial, CN and CA signature (128 bytes):
  serial (8) || r || s (96) || CN (24, NUL padded)

Template v1: X.509 v3, serial as given (positive: top bit cleared),
ecdsa-with-SHA384, issuer = CA subject (DER copied), validity
19700101000000Z - 99991231235959Z (GeneralizedTime), subject CN=<CN>,
P-384 key, extensions: basicConstraints critical CA:FALSE, keyUsage
critical digitalSignature, authorityKeyIdentifier = CA subject key id.

Usage:
  dbl_deviceid.py issue CA_CRT CA_KEY PUBKEY CN [-N engine] -o slot.bin [--cert out.der]
  dbl_deviceid.py cert CA_CRT PUBKEY slot.bin -o out.der    rebuild + verify chain
  dbl_deviceid.py verify PUBKEY NONCE SIG                   attestation, key known
  dbl_deviceid.py check CA_CRT PUBKEY slot.bin NONCE SIG    cert + attestation; prints CN

  PUBKEY  output of "dbl-tee deviceid-pubkey" (97 bytes hex, 04 || X || Y)
  NONCE   hex, 1-64 bytes; SIG: output of "dbl-tee attest NONCE" (96 bytes hex)
  CA_KEY  PEM file, or with -N an engine key ID (pkcs11: URI, OPENSSL_CONF)
  slot.bin: the 128-byte deviceid slot (trailing bytes ignored)
"""

import argparse
import os
import re
import sys
import tempfile

from cryptography import x509
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import ec
from dbl_asn1 import (
    RunError,
    der_int,
    ecdsa_sign,
    ecdsa_verify,
    oid,
    pub_point,
    read_tlv,
    rs_to_sig,
    run,
    seq,
    tlv,
)

SLOT_SIZE = 128
SERIAL_LEN = 8
SIG_LEN = 96
CN_MAX = 24
ATTEST_PREFIX = b"dbl-attest-v1"
ALG_ECDSA_SHA384 = bytes.fromhex("300a06082a8648ce3d040303")


def die(msg):
    sys.exit(f"dbl_deviceid: {msg}")


def pubkey(hexs):
    """P-384 public key from 04 || X || Y hex, point validated"""
    if not re.fullmatch(r"04[0-9a-fA-F]{192}", hexs):
        die("PUBKEY: 97 bytes as hex, SEC1 uncompressed (04 || X || Y)")
    try:
        return pub_point(bytes.fromhex(hexs)[1:])
    except ValueError:
        die("PUBKEY: not a point on P-384")


def spki_der(pub):
    return pub.public_bytes(
        serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo
    )


def check_cn(cn):
    if not re.fullmatch(r"[\x20-\x7e]{1,%d}" % CN_MAX, cn):
        die(f"CN: 1-{CN_MAX} printable ASCII characters")
    return cn


def ca_info(path):
    """CA certificate: cert, subject DER (bytes as issued), subject key id"""
    ca = x509.load_pem_x509_certificate(open(path, "rb").read())
    pub = ca.public_key()
    if not isinstance(pub, ec.EllipticCurvePublicKey) or pub.curve.name != "secp384r1":
        die(f"{path}: CA key is not P-384")
    try:
        ski = ca.extensions.get_extension_for_class(
            x509.SubjectKeyIdentifier
        ).value.digest
    except x509.ExtensionNotFound:
        die(f"{path}: CA has no subject key identifier")
    # Subject DER copied, not re-encoded: TBS = version, serial, alg, issuer, validity, subject
    tbs, i = ca.tbs_certificate_bytes, 0
    _, body, _ = read_tlv(tbs, 0)
    for _ in range(5):
        _, _, i = read_tlv(body, i)
    _, _, j = read_tlv(body, i)
    return ca, body[i:j], ski


def tbs(ca_subject, ca_ski, serial, cn, pub):
    critical = tlv(0x01, b"\xff")
    return seq(
        tlv(0xA0, der_int(2)),
        der_int(serial),
        ALG_ECDSA_SHA384,
        ca_subject,
        seq(tlv(0x18, b"19700101000000Z"), tlv(0x18, b"99991231235959Z")),
        seq(tlv(0x31, seq(oid("2.5.4.3"), tlv(0x0C, cn.encode())))),
        spki_der(pub),
        tlv(
            0xA3,
            seq(
                # basicConstraints CA:FALSE, keyUsage digitalSignature, AKI keyid
                seq(oid("2.5.29.19"), critical, tlv(0x04, seq())),
                seq(oid("2.5.29.15"), critical, tlv(0x04, tlv(0x03, b"\x07\x80"))),
                seq(oid("2.5.29.35"), tlv(0x04, seq(tlv(0x80, ca_ski)))),
            ),
        ),
    )


def cert(tbs_der, rs):
    return seq(tbs_der, ALG_ECDSA_SHA384, tlv(0x03, b"\0" + rs_to_sig(rs)))


def slot_pack(serial, rs, cn):
    return serial + rs + cn.encode().ljust(CN_MAX, b"\0")


def slot_unpack(b):
    if len(b) < SLOT_SIZE:
        die(f"slot: {len(b)} bytes, want {SLOT_SIZE}")
    serial, rs = b[:SERIAL_LEN], b[SERIAL_LEN : SERIAL_LEN + SIG_LEN]
    cn = b[SERIAL_LEN + SIG_LEN : SLOT_SIZE].rstrip(b"\0")
    try:
        return serial, rs, check_cn(cn.decode("ascii"))
    except UnicodeDecodeError:
        die("slot: CN not ASCII")


def rebuild(ca_crt, pub_hex, slot):
    ca, subject, ski = ca_info(ca_crt)
    serial, rs, cn = slot_unpack(slot)
    t = tbs(subject, ski, serial, cn, pubkey(pub_hex))
    if not ecdsa_verify(t, rs, ca.public_key()):
        die("certificate signature does not verify with the CA")
    return cert(t, rs), cn


def cmd_issue(a):
    ca, subject, ski = ca_info(a.ca_crt)
    serial = bytearray(os.urandom(SERIAL_LEN))
    serial[0] = (serial[0] & 0x7F) | 0x01  # positive, full length
    serial = bytes(serial)
    t = tbs(subject, ski, serial, check_cn(a.cn), pubkey(a.pubkey))
    rs = ecdsa_sign(t, a.ca_key, a.engine, 48)
    if not ecdsa_verify(t, rs, ca.public_key()):
        die("CA signature does not verify with CA_CRT (wrong key?)")
    c = cert(t, rs)
    # Strict X.509 chain check of the template (openssl, as a relying party would)
    with tempfile.TemporaryDirectory() as d:
        p = os.path.join(d, "c.pem")
        open(p, "wb").write(
            x509.load_der_x509_certificate(c).public_bytes(serialization.Encoding.PEM)
        )
        run(
            "openssl",
            "verify",
            "-no_check_time",
            "-x509_strict",
            "-CAfile",
            a.ca_crt,
            p,
        )
    open(a.output, "wb").write(slot_pack(serial, rs, a.cn))
    if a.cert:
        open(a.cert, "wb").write(c)


def cmd_cert(a):
    c, _ = rebuild(a.ca_crt, a.pubkey, open(a.slot, "rb").read())
    open(a.output, "wb").write(c)


def attest_ok(pub_hex, nonce_hex, sig_hex):
    if not re.fullmatch(r"([0-9a-fA-F]{2}){1,64}", nonce_hex):
        die("NONCE: 1-64 bytes as hex")
    if not re.fullmatch(r"[0-9a-fA-F]{192}", sig_hex):
        die("SIG: 96 bytes as hex")
    msg = ATTEST_PREFIX + bytes.fromhex(nonce_hex)
    return ecdsa_verify(msg, bytes.fromhex(sig_hex), pubkey(pub_hex))


def cmd_verify(a):
    if not attest_ok(a.pubkey, a.nonce, a.sig):
        die("signature does not verify")


def cmd_check(a):
    _, cn = rebuild(a.ca_crt, a.pubkey, open(a.slot, "rb").read())
    if not attest_ok(a.pubkey, a.nonce, a.sig):
        die("attestation signature does not verify")
    print(f"CN={cn}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("issue")
    for n in ("ca_crt", "ca_key", "pubkey", "cn"):
        p.add_argument(n)
    p.add_argument("-N", "--engine")
    p.add_argument("-o", "--output", required=True)
    p.add_argument("--cert")
    p = sub.add_parser("cert")
    for n in ("ca_crt", "pubkey", "slot"):
        p.add_argument(n)
    p.add_argument("-o", "--output", required=True)
    p = sub.add_parser("verify")
    for n in ("pubkey", "nonce", "sig"):
        p.add_argument(n)
    p = sub.add_parser("check")
    for n in ("ca_crt", "pubkey", "slot", "nonce", "sig"):
        p.add_argument(n)
    a = ap.parse_args()
    try:
        {
            "issue": cmd_issue,
            "cert": cmd_cert,
            "verify": cmd_verify,
            "check": cmd_check,
        }[a.cmd](a)
    except RunError as e:
        die(e)


if __name__ == "__main__":
    main()
