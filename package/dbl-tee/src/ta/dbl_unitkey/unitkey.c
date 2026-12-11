// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 Deadband Inc.
/*
 * Unit keys, derived from the hardware unique key (dbl_key.h)
 * - slot keys 0-7 (P-256): hashes form the STM32 ROM public key table.
 *   A slot key signs FSBLs (ROM check) and the two TF-A root certs
 *   (trusted key certificate, STM32MP config certificate).
 * - world keys W_s / W_c (P-256): TF-A key + content certificates of
 *   stock / service FIPs.
 *
 * Built into every OP-TEE (stock and service), same UUID, same keys.
 * Stock signs only TF-A certs, inputs from TA keys or a DBL manifest
 * (RSA-3072, built-in keys).
 * Service build (DBL_SERVICE) also signs any FSBL with the caller's pk_idx
 * and image_version. The ROM revokes all lower slots and raises its version
 * counter when it boots the result (per UM2885).
 * Stock build with the user presence PTA (CFG_USER_PRESENCE_PTA) signs FSBLs
 * after a button press, with STOCK_FSBL_SLOT and STOCK_FSBL_VERSION only
 *
 * The TA does not enforce the W_s / W_c split. The split is a host-side
 * convention (dbl-provision, dbl_rescue.py), the service FIP's U-Boot
 * only continues on USB DFU boot pins.
 *
 * Requires hardware SAES (BR2_PACKAGE_DBL_SOC_STM32MP135F).
 * On STM32MP13xD OP-TEE derives from an all-zero insecure HUK, every such device
 * has the same, publicly computable key.
 *
 * Changing DERIVE_LABEL or the UUID changes every device's keys.
 */
#include <dbl_key.h>
#include <dbl_manifest_keys.h>
#include <dbl_tbb.h>
#include <dbl_tee.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>
#include <string.h>
#include <tee_internal_api.h>
#include <util.h>

/* Derivation input = label || slot || counter (dbl_key.h adds the counter) */
#define DERIVE_LABEL	"dbl-unitkey-v1"

/* STM32 header v2 (support/verified-boot/stm32_sign.py documents the layout) */
#define HDR_MAGIC		"STM2"
#define HDR_VERSION		0x00020000
#define HDR_BASE_LEN		0x80
#define HDR_EXT_LEN		0x180
#define HDR_SIG_RANGE		0x48
#define HDR_EXT_AUTH		(1U << 0)
#define HDR_EXT_PAD		(1U << 31)
#define AUTH_TYPE		0x02005453
#define PAD_TYPE		0xFFFF5453
#define ALGO_P256		1
#define AUTH_LEN		(8 + 12 + 64 + 32 * DBL_UNITKEY_SLOTS)
#define PAYLOAD_ALIGN		32

/* World keys: label || world || counter */
#define WORLD_LABEL	"dbl-world-v1"

#if defined(DBL_SERVICE) || defined(CFG_USER_PRESENCE_PTA)
#define HAS_SIGN_FSBL
#endif

#if !defined(DBL_SERVICE) && defined(CFG_USER_PRESENCE_PTA)
#include <pta_user_presence.h>

/*
 * Stock FSBL slot and version. Warning: higher values revoke slots or raise
 * the ROM version counter. Raise only to prevent FSBL rollback if required!
 */
#define STOCK_FSBL_SLOT		0
#define STOCK_FSBL_VERSION	0
/* Button press timeout and poll period */
#define PRESENCE_TIMEOUT_MS	30000
#define PRESENCE_POLL_MS	50
#endif

static TEE_Result load_slot(uint32_t slot, mbedtls_ecp_keypair *kp)
{
	uint8_t label[sizeof(DERIVE_LABEL)] = DERIVE_LABEL;

	if (slot >= DBL_UNITKEY_SLOTS)
		return TEE_ERROR_BAD_PARAMETERS;
	/* Label's NUL is replaced by the slot */
	label[sizeof(label) - 1] = slot;
	return dbl_key_load(label, sizeof(label), kp);
}

static TEE_Result load_world(uint32_t world, mbedtls_ecp_keypair *kp)
{
	uint8_t label[sizeof(WORLD_LABEL)] = WORLD_LABEL;

	if (world >= DBL_WORLDS)
		return TEE_ERROR_BAD_PARAMETERS;
	label[sizeof(label) - 1] = world;
	return dbl_key_load(label, sizeof(label), kp);
}

/* X || Y of a slot (world = false) or world key */
static TEE_Result key_xy(bool world, uint32_t idx, uint8_t xy[64])
{
	mbedtls_ecp_keypair kp;
	TEE_Result res = TEE_ERROR_GENERIC;

	mbedtls_ecp_keypair_init(&kp);
	res = world ? load_world(idx, &kp) : load_slot(idx, &kp);
	if (!res)
		res = dbl_key_xy(&kp, xy);
	mbedtls_ecp_keypair_free(&kp);
	return res;
}

static TEE_Result slot_xy(uint32_t slot, uint8_t xy[64])
{
	return key_xy(false, slot, xy);
}

static TEE_Result get_pubkeys(uint32_t pt, TEE_Param params[TEE_NUM_PARAMS])
{
	uint8_t xy[DBL_UNITKEY_SLOTS][64] = { };
	TEE_Result res = TEE_ERROR_GENERIC;
	uint32_t i = 0;

	if (pt != TEE_PARAM_TYPES(TEE_PARAM_TYPE_MEMREF_OUTPUT,
				  TEE_PARAM_TYPE_NONE,
				  TEE_PARAM_TYPE_NONE,
				  TEE_PARAM_TYPE_NONE))
		return TEE_ERROR_BAD_PARAMETERS;
	if (params[0].memref.size < sizeof(xy)) {
		params[0].memref.size = sizeof(xy);
		return TEE_ERROR_SHORT_BUFFER;
	}

	for (i = 0; i < DBL_UNITKEY_SLOTS; i++) {
		res = slot_xy(i, xy[i]);
		if (res)
			return res;
	}
	memcpy(params[0].memref.buffer, xy, sizeof(xy));
	params[0].memref.size = sizeof(xy);
	return TEE_SUCCESS;
}

static TEE_Result put_img(TEE_Param *p, const uint8_t *img, size_t len)
{
	if (p->memref.size < len) {
		p->memref.size = len;
		return TEE_ERROR_SHORT_BUFFER;
	}
	memcpy(p->memref.buffer, img, len);
	p->memref.size = len;
	return TEE_SUCCESS;
}

#ifdef HAS_SIGN_FSBL
static void put_u32(uint8_t *p, uint32_t v)
{
	p[0] = v;
	p[1] = v >> 8;
	p[2] = v >> 16;
	p[3] = v >> 24;
}

static uint32_t get_u32(const uint8_t *p)
{
	return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Writes 512-byte header at img (payload already at img + 0x200) */
static TEE_Result fsbl_header(uint8_t *img, size_t payload_len,
			      uint32_t pk_idx, uint32_t version,
			      uint32_t entry, uint32_t load, uint32_t btype,
			      const uint8_t xy_all[DBL_UNITKEY_SLOTS][64])
{
	uint8_t *auth = img + HDR_BASE_LEN;
	uint8_t *pad = auth + AUTH_LEN;
	uint8_t algo[4] = { };
	uint32_t csum = 0;
	size_t i = 0;

	memset(img, 0, DBL_FSBL_HEADER_SIZE);
	for (i = 0; i < payload_len; i++)
		csum += img[DBL_FSBL_HEADER_SIZE + i];

	memcpy(img, HDR_MAGIC, 4);
	put_u32(img + 0x44, csum);
	put_u32(img + 0x48, HDR_VERSION);
	put_u32(img + 0x4c, payload_len);
	put_u32(img + 0x50, entry);
	put_u32(img + 0x58, load);
	put_u32(img + 0x60, version);
	put_u32(img + 0x64, HDR_EXT_AUTH | HDR_EXT_PAD);
	put_u32(img + 0x68, HDR_EXT_LEN);
	put_u32(img + 0x6c, btype);

	put_u32(auth, AUTH_TYPE);
	put_u32(auth + 4, AUTH_LEN);
	put_u32(auth + 8, pk_idx);
	put_u32(auth + 12, DBL_UNITKEY_SLOTS);
	put_u32(auth + 16, ALGO_P256);
	memcpy(auth + 20, xy_all[pk_idx], 64);
	/* pk_hashes[i] = SHA-256(u32 algo || X || Y) */
	put_u32(algo, ALGO_P256);
	for (i = 0; i < DBL_UNITKEY_SLOTS; i++) {
		mbedtls_sha256_context sha;
		int ret = 0;

		mbedtls_sha256_init(&sha);
		ret = mbedtls_sha256_starts(&sha, 0) ||
		      mbedtls_sha256_update(&sha, algo, sizeof(algo)) ||
		      mbedtls_sha256_update(&sha, xy_all[i], 64) ||
		      mbedtls_sha256_finish(&sha, auth + 84 + 32 * i);
		mbedtls_sha256_free(&sha);
		if (ret)
			return TEE_ERROR_GENERIC;
	}

	put_u32(pad, PAD_TYPE);
	put_u32(pad + 4, HDR_EXT_LEN - AUTH_LEN);
	return TEE_SUCCESS;
}

/*
 * Signs the STM32 image in img (client copy in a DBL_FSBL_MAX +
 * PAYLOAD_ALIGN buffer) for slot pk_idx with image_version. in_len = bytes
 * copied. On success *out_len = signed length
 */
static TEE_Result fsbl_sign_img(uint8_t *img, size_t in_len, uint32_t pk_idx,
				uint32_t version, size_t *out_len)
{
	uint8_t xy_all[DBL_UNITKEY_SLOTS][64] = { };
	uint8_t hash[32] = { };
	mbedtls_ecp_keypair kp;
	uint32_t entry = 0;
	uint32_t load = 0;
	uint32_t btype = 0;
	size_t payload_len = 0;
	size_t padded_len = 0;
	TEE_Result res = TEE_ERROR_GENERIC;
	uint32_t i = 0;

	if (pk_idx >= DBL_UNITKEY_SLOTS || in_len < DBL_FSBL_HEADER_SIZE)
		return TEE_ERROR_BAD_PARAMETERS;
	if (memcmp(img, HDR_MAGIC, 4) || get_u32(img + 0x48) != HDR_VERSION ||
	    get_u32(img + 0x68) != HDR_EXT_LEN)
		return TEE_ERROR_BAD_FORMAT;
	payload_len = get_u32(img + 0x4c);
	entry = get_u32(img + 0x50);
	load = get_u32(img + 0x58);
	btype = get_u32(img + 0x6c);
	if (payload_len > in_len - DBL_FSBL_HEADER_SIZE)
		return TEE_ERROR_BAD_FORMAT;
	/* Zero padding past the payload (bytes from the input are dropped) */
	padded_len = ROUNDUP(payload_len, PAYLOAD_ALIGN);
	memset(img + DBL_FSBL_HEADER_SIZE + payload_len, 0,
	       padded_len - payload_len);
	*out_len = DBL_FSBL_HEADER_SIZE + padded_len;

	for (i = 0; i < DBL_UNITKEY_SLOTS; i++) {
		res = slot_xy(i, xy_all[i]);
		if (res)
			return res;
	}
	res = fsbl_header(img, padded_len, pk_idx, version, entry, load, btype,
			  xy_all);
	if (res)
		return res;

	if (mbedtls_sha256(img + HDR_SIG_RANGE, *out_len - HDR_SIG_RANGE, hash,
			   0))
		return TEE_ERROR_GENERIC;
	mbedtls_ecp_keypair_init(&kp);
	res = load_slot(pk_idx, &kp);
	if (!res)
		res = dbl_key_sign(&kp, hash, img + 4);
	mbedtls_ecp_keypair_free(&kp);
	return res;
}

/* Copies a client STM32 image into a new buffer (TEE_Free it) */
static TEE_Result copy_img(const TEE_Param *p, uint8_t **img)
{
	if (p->memref.size < DBL_FSBL_HEADER_SIZE ||
	    p->memref.size > DBL_FSBL_MAX)
		return TEE_ERROR_BAD_PARAMETERS;
	*img = TEE_Malloc(DBL_FSBL_MAX + PAYLOAD_ALIGN, TEE_MALLOC_FILL_ZERO);
	if (!*img)
		return TEE_ERROR_OUT_OF_MEMORY;
	/* Copy first, the client can change shared memory at any time */
	memcpy(*img, p->memref.buffer, p->memref.size);
	return TEE_SUCCESS;
}

#ifdef PRESENCE_TIMEOUT_MS
/* Waits for a new button press, TEE_ERROR_TIMEOUT after PRESENCE_TIMEOUT_MS */
static TEE_Result wait_presence(void)
{
	const TEE_UUID uuid = PTA_USER_PRESENCE_UUID;
	TEE_TASessionHandle s = TEE_HANDLE_NULL;
	TEE_Param p[TEE_NUM_PARAMS] = { };
	TEE_Result res = TEE_ERROR_GENERIC;
	uint32_t none = TEE_PARAM_TYPES(TEE_PARAM_TYPE_NONE,
					TEE_PARAM_TYPE_NONE,
					TEE_PARAM_TYPE_NONE,
					TEE_PARAM_TYPE_NONE);

	res = TEE_OpenTASession(&uuid, TEE_TIMEOUT_INFINITE, 0, NULL, &s,
				NULL);
	if (res)
		return res;
	p[0].value.a = PRESENCE_TIMEOUT_MS;
	res = TEE_InvokeTACommand(s, TEE_TIMEOUT_INFINITE,
				  PTA_USER_PRESENCE_CMD_ARM,
				  TEE_PARAM_TYPES(TEE_PARAM_TYPE_VALUE_INPUT,
						  TEE_PARAM_TYPE_NONE,
						  TEE_PARAM_TYPE_NONE,
						  TEE_PARAM_TYPE_NONE),
				  p, NULL);
	/* PTA ends the request on a press or timeout */
	while (!res) {
		res = TEE_InvokeTACommand(s, TEE_TIMEOUT_INFINITE,
					  PTA_USER_PRESENCE_CMD_POLL, none,
					  p, NULL);
		if (res != TEE_ERROR_NO_DATA)
			break;
		TEE_Wait(PRESENCE_POLL_MS);
		res = TEE_SUCCESS;
	}
	TEE_CloseTASession(s);
	return res;
}
#else
/* Service OP-TEE runs only in a consent session, no press needed */
static TEE_Result wait_presence(void)
{
	return TEE_SUCCESS;
}
#endif

/* Signs any FSBL, see DBL_UNITKEY_CMD_SIGN_FSBL */
static TEE_Result sign_fsbl(uint32_t pt, TEE_Param params[TEE_NUM_PARAMS])
{
	uint8_t *img = NULL;
	size_t out_len = 0;
	TEE_Result res = TEE_ERROR_GENERIC;

	if (pt != TEE_PARAM_TYPES(TEE_PARAM_TYPE_VALUE_INPUT,
				  TEE_PARAM_TYPE_MEMREF_INPUT,
				  TEE_PARAM_TYPE_MEMREF_OUTPUT,
				  TEE_PARAM_TYPE_NONE))
		return TEE_ERROR_BAD_PARAMETERS;
#ifdef PRESENCE_TIMEOUT_MS
	if (params[0].value.a != STOCK_FSBL_SLOT ||
	    params[0].value.b != STOCK_FSBL_VERSION)
		return TEE_ERROR_ACCESS_DENIED;
#endif
	res = copy_img(&params[1], &img);
	if (res)
		return res;
	res = wait_presence();
	if (!res)
		res = fsbl_sign_img(img, params[1].memref.size,
				    params[0].value.a, params[0].value.b,
				    &out_len);
	if (!res)
		res = put_img(&params[2], img, out_len);
	TEE_Free(img);
	return res;
}
#endif

/*
 * Copies and verifies a manifest blob (manifest || RSA-3072 signature)
 * against the built-in keys (dbl_manifest_keys.h).
 */
static TEE_Result manifest_load(const TEE_Param *p, struct dbl_manifest *m)
{
	uint8_t blob[DBL_MANIFEST_BLOB_SIZE];
	uint8_t hash[32] = { };
	TEE_Result res = TEE_ERROR_SECURITY;
	size_t i = 0;

	if (p->memref.size != sizeof(blob))
		return TEE_ERROR_BAD_PARAMETERS;
	/* Copy first, the client can change shared memory at any time */
	memcpy(blob, p->memref.buffer, sizeof(blob));
	if (mbedtls_sha256(blob, DBL_MANIFEST_SIZE, hash, 0))
		return TEE_ERROR_GENERIC;

	for (i = 0; i < ARRAY_SIZE(dbl_manifest_keys) && res; i++) {
		mbedtls_pk_context pk;

		mbedtls_pk_init(&pk);
		if (!mbedtls_pk_parse_public_key(&pk, dbl_manifest_keys[i].der,
						 dbl_manifest_keys[i].len) &&
		    mbedtls_pk_get_type(&pk) == MBEDTLS_PK_RSA &&
		    mbedtls_pk_get_bitlen(&pk) == 3072 &&
		    !mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA256, hash,
				       sizeof(hash),
				       blob + DBL_MANIFEST_SIZE,
				       DBL_MANIFEST_SIG_SIZE))
			res = TEE_SUCCESS;
		mbedtls_pk_free(&pk);
	}
	if (res)
		return res;

	memcpy(m, blob, sizeof(*m));
	if (memcmp(m->magic, DBL_MANIFEST_MAGIC, 4) ||
	    m->format != DBL_MANIFEST_FORMAT)
		return TEE_ERROR_BAD_FORMAT;
	return TEE_SUCCESS;
}

static TEE_Result get_world_pubkeys(uint32_t pt,
				    TEE_Param params[TEE_NUM_PARAMS])
{
	uint8_t xy[DBL_WORLDS][64] = { };
	TEE_Result res = TEE_ERROR_GENERIC;
	uint32_t i = 0;

	if (pt != TEE_PARAM_TYPES(TEE_PARAM_TYPE_MEMREF_OUTPUT,
				  TEE_PARAM_TYPE_NONE,
				  TEE_PARAM_TYPE_NONE,
				  TEE_PARAM_TYPE_NONE))
		return TEE_ERROR_BAD_PARAMETERS;
	if (params[0].memref.size < sizeof(xy)) {
		params[0].memref.size = sizeof(xy);
		return TEE_ERROR_SHORT_BUFFER;
	}
	for (i = 0; i < DBL_WORLDS; i++) {
		res = key_xy(true, i, xy[i]);
		if (res)
			return res;
	}
	memcpy(params[0].memref.buffer, xy, sizeof(xy));
	params[0].memref.size = sizeof(xy);
	return TEE_SUCCESS;
}

/*
 * One template v1 certificate. Inputs come from TA keys and the verified
 * manifest only.
 *   tkc     slot key, lists W (both worlds of the TKC = W of the FIP kind)
 *   cfg     slot key, manifest fw_config
 *   tos-key, nt-key   W, list W (one key per FIP kind)
 *   tos, nt           W, manifest image hashes of the FIP kind
 */
static TEE_Result sign_cert(uint32_t pt, TEE_Param params[TEE_NUM_PARAMS])
{
	struct dbl_manifest m = { };
	struct dbl_tbb_in in = { };
	uint8_t signer[64] = { };
	uint8_t tbs[DBL_TBB_TBS_MAX];
	uint8_t der[DBL_TBB_CERT_MAX];
	uint8_t hash[32] = { };
	uint8_t rs[64] = { };
	mbedtls_ecp_keypair kp;
	uint32_t type = 0;
	uint32_t slot = 0;
	uint32_t world = 0;
	bool by_slot = false;
	bool needs_manifest = false;
	size_t tbs_len = 0;
	size_t der_len = 0;
	TEE_Result res = TEE_ERROR_GENERIC;

	if (TEE_PARAM_TYPE_GET(pt, 0) != TEE_PARAM_TYPE_VALUE_INPUT ||
	    TEE_PARAM_TYPE_GET(pt, 2) != TEE_PARAM_TYPE_MEMREF_OUTPUT ||
	    (TEE_PARAM_TYPE_GET(pt, 3) != TEE_PARAM_TYPE_NONE &&
	     TEE_PARAM_TYPE_GET(pt, 3) != TEE_PARAM_TYPE_MEMREF_OUTPUT))
		return TEE_ERROR_BAD_PARAMETERS;
	type = params[0].value.a;
	slot = params[0].value.b & 0xff;
	world = (params[0].value.b >> 8) & 0xff;
	if (slot >= DBL_UNITKEY_SLOTS || world >= DBL_WORLDS ||
	    params[0].value.b >> 16)
		return TEE_ERROR_BAD_PARAMETERS;

	switch (type) {
	case DBL_TBB_TKC:
		by_slot = true;
		break;
	case DBL_TBB_CFG:
		by_slot = true;
		needs_manifest = true;
		break;
	case DBL_TBB_TOS_KEY:
	case DBL_TBB_NT_KEY:
		break;
	case DBL_TBB_TOS:
	case DBL_TBB_NT:
		needs_manifest = true;
		break;
	default:
		return TEE_ERROR_BAD_PARAMETERS;
	}

	if (needs_manifest) {
		if (TEE_PARAM_TYPE_GET(pt, 1) != TEE_PARAM_TYPE_MEMREF_INPUT)
			return TEE_ERROR_BAD_PARAMETERS;
		res = manifest_load(&params[1], &m);
		if (res)
			return res;
	}

	/* Listed key (tkc, key certs) = W of the FIP kind */
	res = key_xy(true, world, in.key[0]);
	if (res)
		return res;
	memcpy(in.key[1], in.key[0], 64);
	switch (type) {
	case DBL_TBB_CFG:
		memcpy(in.hash[0], m.fw_config_sha256, 32);
		break;
	case DBL_TBB_TOS:
		memcpy(in.hash[0], m.fip[world].tos_fw, 32);
		memcpy(in.hash[1], m.fip[world].tos_fw_extra1, 32);
		memcpy(in.hash[2], m.fip[world].tos_fw_extra2, 32);
		break;
	case DBL_TBB_NT:
		memcpy(in.hash[0], m.fip[world].nt_fw, 32);
		break;
	default:
		break;
	}

	mbedtls_ecp_keypair_init(&kp);
	res = by_slot ? load_slot(slot, &kp) : load_world(world, &kp);
	if (!res)
		res = dbl_key_xy(&kp, signer);
	if (res)
		goto out;
	res = TEE_ERROR_GENERIC;
	tbs_len = dbl_tbb_tbs(type, signer, &in, tbs, sizeof(tbs));
	if (!tbs_len || mbedtls_sha256(tbs, tbs_len, hash, 0))
		goto out;
	res = dbl_key_sign(&kp, hash, rs);
	if (res)
		goto out;
	res = TEE_ERROR_GENERIC;
	der_len = dbl_tbb_cert(tbs, tbs_len, rs, der, sizeof(der));
	if (!der_len)
		goto out;
	res = put_img(&params[2], der, der_len);
	if (!res && TEE_PARAM_TYPE_GET(pt, 3) == TEE_PARAM_TYPE_MEMREF_OUTPUT)
		res = put_img(&params[3], rs, sizeof(rs));
out:
	mbedtls_ecp_keypair_free(&kp);
	return res;
}

TEE_Result TA_CreateEntryPoint(void)
{
	return TEE_SUCCESS;
}

void TA_DestroyEntryPoint(void)
{
}

TEE_Result TA_OpenSessionEntryPoint(uint32_t param_types __unused,
				    TEE_Param params[TEE_NUM_PARAMS] __unused,
				    void **sess_ctx __unused)
{
	return TEE_SUCCESS;
}

void TA_CloseSessionEntryPoint(void *sess_ctx __unused)
{
}

TEE_Result TA_InvokeCommandEntryPoint(void *sess_ctx __unused, uint32_t cmd,
				      uint32_t param_types,
				      TEE_Param params[TEE_NUM_PARAMS])
{
	switch (cmd) {
	case DBL_UNITKEY_CMD_GET_PUBKEYS:
		return get_pubkeys(param_types, params);
#ifdef HAS_SIGN_FSBL
	case DBL_UNITKEY_CMD_SIGN_FSBL:
		return sign_fsbl(param_types, params);
#endif
	case DBL_UNITKEY_CMD_GET_WORLD_PUBKEYS:
		return get_world_pubkeys(param_types, params);
	case DBL_UNITKEY_CMD_SIGN_CERT:
		return sign_cert(param_types, params);
	default:
		return TEE_ERROR_NOT_SUPPORTED;
	}
}
