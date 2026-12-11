/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 Deadband Inc. */
/*
 * TF-A TBB certificates, fixed template v1 (support/verified-boot/dbl_tbb_cert.py writes
 * the same bytes). Everything but the signature is fixed or public and a
 * certificate can be rebuilt from its inputs plus r || s
 *
 * X.509 v3, serial = type number, issuer = subject = CN, validity
 * 19700101000000Z - 99991231235959Z (GeneralizedTime), P-256 subject key =
 * signer (self-signed), ecdsa-with-SHA256, extensions all critical, first
 * NV counter (0), then the TBBR extensions of the type. No SKI/AKI/
 * basicConstraints (TF-A ignores them)
 *
 * Header-only, plain DER writer (no mbedTLS x509write, fixed byte layout)
 */
#ifndef DBL_TBB_H
#define DBL_TBB_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define DBL_TBB_TEMPLATE	1
#define DBL_TBB_XY_LEN		64
#define DBL_TBB_HASH_LEN	32

/* Certificate types (= serial numbers) */
#define DBL_TBB_TKC		1	/* trusted key cert: tw, ntw */
#define DBL_TBB_CFG		2	/* STM32MP config cert: fw_config */
#define DBL_TBB_TOS_KEY		3	/* trusted OS key cert: pk */
#define DBL_TBB_TOS		4	/* trusted OS content: tos-fw, extra1, extra2 */
#define DBL_TBB_NT_KEY		5	/* non-trusted key cert: pk */
#define DBL_TBB_NT		6	/* non-trusted content: nt-fw */
#define DBL_TBB_TYPES		6

/* Upper bound of a template v1 TBS / certificate (largest: tos, 659 B) */
#define DBL_TBB_TBS_MAX		640
#define DBL_TBB_CERT_MAX	768

/*
 * Inputs: two keys (X || Y) and up to three hashes, per type:
 *   tkc      key[0] = trusted world, key[1] = non-trusted world
 *   tos-key  key[0] = content cert key      nt-key  key[0] = content cert key
 *   cfg      hash[0] = fw_config
 *   tos      hash[0] = tos-fw, hash[1] = tos-fw-extra1, hash[2] = extra2
 *   nt       hash[0] = nt-fw
 */
struct dbl_tbb_in {
	uint8_t key[2][DBL_TBB_XY_LEN];
	uint8_t hash[3][DBL_TBB_HASH_LEN];
};

/* SHA-256 of empty input: tos-fw-extra2 when the FIP has none */
static const uint8_t dbl_tbb_empty_sha256[DBL_TBB_HASH_LEN] = {
	0xe3, 0xb0, 0xc4, 0x42, 0x98, 0xfc, 0x1c, 0x14, 0x9a, 0xfb, 0xf4,
	0xc8, 0x99, 0x6f, 0xb9, 0x24, 0x27, 0xae, 0x41, 0xe4, 0x64, 0x9b,
	0x93, 0x4c, 0xa4, 0x95, 0x99, 0x1b, 0x78, 0x52, 0xb8, 0x55,
};

/* Byte writer: appends, tracks overflow */
struct dbl_der {
	uint8_t *buf;
	size_t len;
	size_t max;
	int err;
};

static inline void dbl_der_put(struct dbl_der *d, const void *p, size_t n)
{
	if (d->err || n > d->max - d->len) {
		d->err = 1;
		return;
	}
	memcpy(d->buf + d->len, p, n);
	d->len += n;
}

static inline void dbl_der_byte(struct dbl_der *d, uint8_t b)
{
	dbl_der_put(d, &b, 1);
}

/* Tag + length, body follows (n < 0x10000) */
static inline void dbl_der_hdr(struct dbl_der *d, uint8_t tag, size_t n)
{
	dbl_der_byte(d, tag);
	if (n < 0x80) {
		dbl_der_byte(d, n);
	} else if (n < 0x100) {
		dbl_der_byte(d, 0x81);
		dbl_der_byte(d, n);
	} else {
		dbl_der_byte(d, 0x82);
		dbl_der_byte(d, n >> 8);
		dbl_der_byte(d, n);
	}
}

static inline size_t dbl_der_hdr_len(size_t n)
{
	return n < 0x80 ? 2 : n < 0x100 ? 3 : 4;
}

/* INTEGER of a 32-byte big-endian unsigned value, minimal encoding */
static inline size_t dbl_der_int32_len(const uint8_t v[32])
{
	size_t i = 0;

	while (i < 31 && !v[i])
		i++;
	return 32 - i + (v[i] & 0x80 ? 1 : 0);
}

static inline void dbl_der_int32(struct dbl_der *d, const uint8_t v[32])
{
	size_t i = 0;
	size_t n = dbl_der_int32_len(v);

	while (i < 31 && !v[i])
		i++;
	dbl_der_hdr(d, 0x02, n);
	if (v[i] & 0x80)
		dbl_der_byte(d, 0);
	dbl_der_put(d, v + i, 32 - i);
}

/* Fixed pieces */
static const uint8_t dbl_tbb_alg[] = {	/* SEQUENCE { ecdsa-with-SHA256 } */
	0x30, 0x0a, 0x06, 0x08, 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x04, 0x03, 0x02,
};
static const uint8_t dbl_tbb_version[] = { 0xa0, 0x03, 0x02, 0x01, 0x02 };
static const uint8_t dbl_tbb_validity[] = {
	0x30, 0x22,
	0x18, 0x0f, '1', '9', '7', '0', '0', '1', '0', '1',
		    '0', '0', '0', '0', '0', '0', 'Z',
	0x18, 0x0f, '9', '9', '9', '9', '1', '2', '3', '1',
		    '2', '3', '5', '9', '5', '9', 'Z',
};
static const uint8_t dbl_tbb_spki_hdr[] = {	/* + 04 || X || Y */
	0x30, 0x59, 0x30, 0x13, 0x06, 0x07, 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x02,
	0x01, 0x06, 0x08, 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x03, 0x01, 0x07, 0x03,
	0x42, 0x00, 0x04,
};
#define DBL_TBB_SPKI_LEN	(sizeof(dbl_tbb_spki_hdr) + DBL_TBB_XY_LEN)
static const uint8_t dbl_tbb_digest_info[] = {	/* + 32-byte hash */
	0x30, 0x31, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03,
	0x04, 0x02, 0x01, 0x05, 0x00, 0x04, 0x20,
};
#define DBL_TBB_DI_LEN		(sizeof(dbl_tbb_digest_info) + DBL_TBB_HASH_LEN)
static const uint8_t dbl_tbb_zero32[DBL_TBB_HASH_LEN];

/* OID 1.3.6.1.4.1.4128.2100.<n> body: prefix + base-128 n */
static const uint8_t dbl_tbb_oid_prefix[] = {
	0x2b, 0x06, 0x01, 0x04, 0x01, 0xa0, 0x20, 0x90, 0x34,
};

static const char *const dbl_tbb_cn[DBL_TBB_TYPES + 1] = {
	[DBL_TBB_TKC] = "Trusted Key Certificate",
	[DBL_TBB_CFG] = "STM32MP config FW Certificate",
	[DBL_TBB_TOS_KEY] = "Trusted OS Firmware Key Certificate",
	[DBL_TBB_TOS] = "Trusted OS Firmware Content Certificate",
	[DBL_TBB_NT_KEY] = "Non-Trusted Firmware Key Certificate",
	[DBL_TBB_NT] = "Non-Trusted Firmware Content Certificate",
};

static inline size_t dbl_tbb_oid_len(unsigned int n)
{
	return sizeof(dbl_tbb_oid_prefix) + (n >= 0x80 ? 2 : 1);
}

/* Extension: SEQUENCE { OID, BOOLEAN TRUE, OCTET STRING { value } } */
struct dbl_tbb_ext {
	unsigned int oid;	/* 2100.<oid> */
	uint8_t kind;		/* 0 int 0, 1 spki, 2 digest info */
	const uint8_t *val;	/* key X || Y or hash */
};

static inline size_t dbl_tbb_ext_val_len(const struct dbl_tbb_ext *e)
{
	return e->kind == 0 ? 3 : e->kind == 1 ? DBL_TBB_SPKI_LEN :
	       DBL_TBB_DI_LEN;
}

static inline size_t dbl_tbb_ext_len(const struct dbl_tbb_ext *e)
{
	size_t o = dbl_tbb_oid_len(e->oid);
	size_t v = dbl_tbb_ext_val_len(e);
	size_t body = 2 + o + 3 + dbl_der_hdr_len(v) + v;

	return dbl_der_hdr_len(body) + body;
}

static inline void dbl_tbb_ext_put(struct dbl_der *d,
				   const struct dbl_tbb_ext *e)
{
	size_t o = dbl_tbb_oid_len(e->oid);
	size_t v = dbl_tbb_ext_val_len(e);

	dbl_der_hdr(d, 0x30, 2 + o + 3 + dbl_der_hdr_len(v) + v);
	dbl_der_hdr(d, 0x06, o);
	dbl_der_put(d, dbl_tbb_oid_prefix, sizeof(dbl_tbb_oid_prefix));
	if (e->oid >= 0x80)
		dbl_der_byte(d, 0x80 | (e->oid >> 7));
	dbl_der_byte(d, e->oid & 0x7f);
	dbl_der_byte(d, 0x01);
	dbl_der_byte(d, 0x01);
	dbl_der_byte(d, 0xff);
	dbl_der_hdr(d, 0x04, v);
	if (e->kind == 0) {
		dbl_der_byte(d, 0x02);
		dbl_der_byte(d, 0x01);
		dbl_der_byte(d, 0x00);
	} else if (e->kind == 1) {
		dbl_der_put(d, dbl_tbb_spki_hdr, sizeof(dbl_tbb_spki_hdr));
		dbl_der_put(d, e->val, DBL_TBB_XY_LEN);
	} else {
		dbl_der_put(d, dbl_tbb_digest_info,
			    sizeof(dbl_tbb_digest_info));
		dbl_der_put(d, e->val, DBL_TBB_HASH_LEN);
	}
}

/* Extensions of a type, returns count, 0 for unknown type */
static inline size_t dbl_tbb_exts(unsigned int type,
				  const struct dbl_tbb_in *in,
				  struct dbl_tbb_ext e[5])
{
	/* TrustedFirmwareNVCounter 2100.1, NonTrustedFirmwareNVCounter 2100.2 */
	unsigned int nv = (type == DBL_TBB_NT_KEY || type == DBL_TBB_NT) ? 2 : 1;

	e[0] = (struct dbl_tbb_ext){ nv, 0, NULL };
	switch (type) {
	case DBL_TBB_TKC:
		e[1] = (struct dbl_tbb_ext){ 302, 1, in->key[0] };
		e[2] = (struct dbl_tbb_ext){ 303, 1, in->key[1] };
		return 3;
	case DBL_TBB_CFG:
		e[1] = (struct dbl_tbb_ext){ 203, 2, dbl_tbb_zero32 };
		e[2] = (struct dbl_tbb_ext){ 204, 2, in->hash[0] };
		return 3;
	case DBL_TBB_TOS_KEY:
		e[1] = (struct dbl_tbb_ext){ 901, 1, in->key[0] };
		return 2;
	case DBL_TBB_NT_KEY:
		e[1] = (struct dbl_tbb_ext){ 1101, 1, in->key[0] };
		return 2;
	case DBL_TBB_TOS:
		e[1] = (struct dbl_tbb_ext){ 1001, 2, in->hash[0] };
		e[2] = (struct dbl_tbb_ext){ 1002, 2, in->hash[1] };
		e[3] = (struct dbl_tbb_ext){ 1003, 2, in->hash[2] };
		e[4] = (struct dbl_tbb_ext){ 1004, 2, dbl_tbb_zero32 };
		return 5;
	case DBL_TBB_NT:
		e[1] = (struct dbl_tbb_ext){ 1201, 2, in->hash[0] };
		e[2] = (struct dbl_tbb_ext){ 1202, 2, dbl_tbb_zero32 };
		return 3;
	default:
		return 0;
	}
}

/* Name: SEQUENCE { SET { SEQUENCE { commonName, UTF8String } } } */
static inline size_t dbl_tbb_name_len(const char *cn)
{
	return 2 + 2 + 2 + 5 + 2 + strlen(cn);
}

static inline void dbl_tbb_name(struct dbl_der *d, const char *cn)
{
	static const uint8_t oid_cn[] = { 0x06, 0x03, 0x55, 0x04, 0x03 };
	size_t n = strlen(cn);

	dbl_der_hdr(d, 0x30, 2 + 2 + 5 + 2 + n);
	dbl_der_hdr(d, 0x31, 2 + 5 + 2 + n);
	dbl_der_hdr(d, 0x30, 5 + 2 + n);
	dbl_der_put(d, oid_cn, sizeof(oid_cn));
	dbl_der_hdr(d, 0x0c, n);
	dbl_der_put(d, cn, n);
}

/*
 * TBSCertificate of a type, signer X || Y. Returns length, 0 on error
 * (unknown type, buffer too small).
 */
static inline size_t dbl_tbb_tbs(unsigned int type, const uint8_t *signer_xy,
				 const struct dbl_tbb_in *in, uint8_t *buf,
				 size_t max)
{
	struct dbl_tbb_ext e[5];
	struct dbl_der d = { buf, 0, max, 0 };
	size_t n_ext = 0;
	size_t ext_body = 0;
	size_t ext_seq = 0;
	size_t name = 0;
	size_t body = 0;
	size_t i = 0;

	if (type < 1 || type > DBL_TBB_TYPES)
		return 0;
	n_ext = dbl_tbb_exts(type, in, e);
	for (i = 0; i < n_ext; i++)
		ext_body += dbl_tbb_ext_len(&e[i]);
	ext_seq = dbl_der_hdr_len(ext_body) + ext_body;
	name = dbl_tbb_name_len(dbl_tbb_cn[type]);
	body = sizeof(dbl_tbb_version) + 3 + sizeof(dbl_tbb_alg) + name +
	       sizeof(dbl_tbb_validity) + name + DBL_TBB_SPKI_LEN +
	       dbl_der_hdr_len(ext_seq) + ext_seq;

	dbl_der_hdr(&d, 0x30, body);
	dbl_der_put(&d, dbl_tbb_version, sizeof(dbl_tbb_version));
	dbl_der_byte(&d, 0x02);
	dbl_der_byte(&d, 0x01);
	dbl_der_byte(&d, type);
	dbl_der_put(&d, dbl_tbb_alg, sizeof(dbl_tbb_alg));
	dbl_tbb_name(&d, dbl_tbb_cn[type]);
	dbl_der_put(&d, dbl_tbb_validity, sizeof(dbl_tbb_validity));
	dbl_tbb_name(&d, dbl_tbb_cn[type]);
	dbl_der_put(&d, dbl_tbb_spki_hdr, sizeof(dbl_tbb_spki_hdr));
	dbl_der_put(&d, signer_xy, DBL_TBB_XY_LEN);
	dbl_der_hdr(&d, 0xa3, ext_seq);
	dbl_der_hdr(&d, 0x30, ext_body);
	for (i = 0; i < n_ext; i++)
		dbl_tbb_ext_put(&d, &e[i]);
	return d.err ? 0 : d.len;
}

/* Certificate = SEQUENCE { tbs, alg, BIT STRING { ECDSA-Sig-Value } } */
static inline size_t dbl_tbb_cert(const uint8_t *tbs, size_t tbs_len,
				  const uint8_t rs[64], uint8_t *buf,
				  size_t max)
{
	struct dbl_der d = { buf, 0, max, 0 };
	size_t rl = dbl_der_int32_len(rs);
	size_t sl = dbl_der_int32_len(rs + 32);
	size_t sig_seq = dbl_der_hdr_len(rl) + rl + dbl_der_hdr_len(sl) + sl;
	size_t bits = 1 + dbl_der_hdr_len(sig_seq) + sig_seq;

	dbl_der_hdr(&d, 0x30, tbs_len + sizeof(dbl_tbb_alg) +
		    dbl_der_hdr_len(bits) + bits);
	dbl_der_put(&d, tbs, tbs_len);
	dbl_der_put(&d, dbl_tbb_alg, sizeof(dbl_tbb_alg));
	dbl_der_hdr(&d, 0x03, bits);
	dbl_der_byte(&d, 0x00);
	dbl_der_hdr(&d, 0x30, sig_seq);
	dbl_der_int32(&d, rs);
	dbl_der_int32(&d, rs + 32);
	return d.err ? 0 : d.len;
}

#endif /* DBL_TBB_H */
