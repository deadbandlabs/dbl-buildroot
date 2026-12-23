# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 Deadband Inc.
"""DER and ECDSA helpers shared by the verified-boot tools.

Template certificates (TF-A TBB, DeviceID) must match the TA's bytes exactly,
so they are written with the minimal DER writer here. Parsing, keys and
signature checks use pyca cryptography. Signing goes through openssl so
engine keys (pkcs11 HSM) work.
"""

import os
import subprocess
import tempfile

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, utils

CURVES = {32: ec.SECP256R1(), 48: ec.SECP384R1()}
HASHES = {32: hashes.SHA256(), 48: hashes.SHA384()}


class RunError(Exception):
    pass


def run(*cmd, data=None):
    """stdout of cmd, RunError with stderr on failure"""
    r = subprocess.run(cmd, input=data, capture_output=True)
    if r.returncode:
        raise RunError(f"{' '.join(cmd[:2])}: {r.stderr.decode().strip()}")
    return r.stdout


def tlv(tag, body):
    n = len(body)
    if n < 0x80:
        hdr = bytes([n])
    else:
        b = n.to_bytes((n.bit_length() + 7) // 8, "big")
        hdr = bytes([0x80 | len(b)]) + b
    return bytes([tag]) + hdr + body


def seq(*items):
    return tlv(0x30, b"".join(items))


def der_int(v):
    """INTEGER from int or big-endian bytes (positive)"""
    if isinstance(v, bytes):
        v = int.from_bytes(v, "big")
    return tlv(0x02, v.to_bytes(v.bit_length() // 8 + 1, "big"))


def oid(dotted):
    parts = [int(x) for x in dotted.split(".")]
    out = bytes([40 * parts[0] + parts[1]])
    for p in parts[2:]:
        enc = [p & 0x7F]
        p >>= 7
        while p:
            enc.append(0x80 | (p & 0x7F))
            p >>= 7
        out += bytes(reversed(enc))
    return tlv(0x06, out)


def read_tlv(b, i):
    """(tag, body, next index) of the TLV at b[i]"""
    tag, n = b[i], b[i + 1]
    i += 2
    if n & 0x80:
        k = n & 0x7F
        n = int.from_bytes(b[i : i + k], "big")
        i += k
    return tag, b[i : i + n], i + n


def pub_point(xy):
    """Public key from raw X || Y (P-256 or P-384), point validated"""
    return ec.EllipticCurvePublicKey.from_encoded_point(
        CURVES[len(xy) // 2], b"\x04" + xy
    )


def point_xy(pub):
    """Raw X || Y of an EC public key"""
    return pub.public_bytes(
        serialization.Encoding.X962, serialization.PublicFormat.UncompressedPoint
    )[1:]


def spki(xy):
    """SubjectPublicKeyInfo DER of raw X || Y"""
    return pub_point(xy).public_bytes(
        serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo
    )


def rs_to_sig(rs):
    """DER ECDSA-Sig-Value of raw r || s"""
    n = len(rs) // 2
    return utils.encode_dss_signature(
        int.from_bytes(rs[:n], "big"), int.from_bytes(rs[n:], "big")
    )


def sig_to_rs(sig, size):
    """Raw r || s, size bytes each, of a DER ECDSA-Sig-Value"""
    r, s = utils.decode_dss_signature(sig)
    return r.to_bytes(size, "big") + s.to_bytes(size, "big")


def ecdsa_verify(data, rs, pub):
    """True if raw r || s signs data for EC public key pub (hash by curve size)"""
    try:
        pub.verify(rs_to_sig(rs), data, ec.ECDSA(HASHES[len(rs) // 2]))
        return True
    except InvalidSignature:
        return False


def engine_args(engine, form="-keyform"):
    """Engine key options. openssl pkey names the format option -inform"""
    return ["-engine", engine, form, "engine"] if engine else []


def openssl_sign(data, key, engine, digest, *opts):
    """DER signature of data from openssl dgst (key PEM, or with engine a key ID)"""
    with tempfile.TemporaryDirectory() as t:
        d = os.path.join(t, "data")
        open(d, "wb").write(data)
        return run(
            "openssl",
            "dgst",
            f"-{digest}",
            "-sign",
            key,
            *engine_args(engine),
            *opts,
            d,
        )


def ecdsa_sign(data, key, engine, size):
    """Raw r || s over data, SHA-256 (size 32) or SHA-384 (size 48)"""
    # RFC 6979 nonce for key files (for reproducible builds, OpenSSL >= 3.2)
    opts = [] if engine else ["-sigopt", "nonce-type:1"]
    return sig_to_rs(openssl_sign(data, key, engine, f"sha{size * 8}", *opts), size)


def p256_xy(path):
    """X || Y of a P-256 key PEM file (public or private)"""
    data = open(path, "rb").read()
    try:
        pub = serialization.load_pem_public_key(data)
    except ValueError:
        pub = serialization.load_pem_private_key(data, None).public_key()
    if not isinstance(pub, ec.EllipticCurvePublicKey) or pub.curve.name != "secp256r1":
        raise RunError(f"{path}: not a P-256 key")
    return point_xy(pub)
