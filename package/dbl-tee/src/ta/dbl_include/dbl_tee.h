/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 Deadband Inc. */
/*
 * Early TA interface, shared by the TAs and the dbl-tee CLI.
 * UUIDs are permanent: the DeviceID key is derived from the TA's UUID.
 * Each UUID is repeated in the TA's user_ta.mk.
 */
#ifndef DBL_TEE_H
#define DBL_TEE_H

#include <stdint.h>

/* df5c8c94-779b-4c86-a5de-cb22935a0886 */
#define DBL_CONSENT_UUID { 0xdf5c8c94, 0x779b, 0x4c86, \
		{ 0xa5, 0xde, 0xcb, 0x22, 0x93, 0x5a, 0x08, 0x86 } }

/*
 * Build mode of the running OP-TEE
 * [out] value[0].a  DBL_MODE_*
 */
#define DBL_CONSENT_CMD_GET_MODE	0

#define DBL_MODE_STOCK			0
#define DBL_MODE_CONSENT		1

/* b691878d-2e1e-4fac-9af0-836ee6a92d34 */
#define DBL_DEVICEID_UUID { 0xb691878d, 0x2e1e, 0x4fac, \
		{ 0x9a, 0xf0, 0x83, 0x6e, 0xe6, 0xa9, 0x2d, 0x34 } }

/*
 * DeviceID public key, P-384, SEC1 uncompressed (0x04 || X || Y)
 * [out] memref[0]  DBL_DEVICEID_PUBKEY_SIZE bytes
 */
#define DBL_DEVICEID_CMD_GET_PUBKEY	0

/*
 * ECDSA P-384 signature over SHA-384(DBL_ATTEST_PREFIX || nonce)
 * [in]  memref[0]  nonce, 1..DBL_ATTEST_NONCE_MAX bytes
 * [out] memref[1]  r || s, DBL_DEVICEID_SIG_SIZE bytes
 */
#define DBL_DEVICEID_CMD_ATTEST		1

#define DBL_DEVICEID_PUBKEY_SIZE	97
#define DBL_DEVICEID_SIG_SIZE		96
#define DBL_ATTEST_PREFIX		"dbl-attest-v1"
#define DBL_ATTEST_NONCE_MAX		64

/*
 * Unit keys (unitkey TA, every OP-TEE build, same UUID = same keys)
 * - slot keys 0-7, P-256: STM32 ROM public key table, sign FSBLs and
 *   TF-A root certs (trusted key cert, STM32MP config cert)
 * - world keys W_s (stock FIPs), W_c (service FIPs), P-256: trusted world =
 *   non-trusted world = content cert key of the FIP kind
 * TF-A certs follow fixed template v1 (dbl_tbb.h)
 */
/* f0a3fe84-5a1e-4d3c-89d3-65cf6b1b0b7e */
#define DBL_UNITKEY_UUID { 0xf0a3fe84, 0x5a1e, 0x4d3c, \
		{ 0x89, 0xd3, 0x65, 0xcf, 0x6b, 0x1b, 0x0b, 0x7e } }

#define DBL_UNITKEY_SLOTS		8
#define DBL_WORLD_STOCK			0
#define DBL_WORLD_SERVICE		1
#define DBL_WORLDS			2

/*
 * Public keys X || Y of all slots, in slot order
 * [out] memref[0]  DBL_UNITKEY_SLOTS * 64 bytes
 */
#define DBL_UNITKEY_CMD_GET_PUBKEYS	0

/*
 * Signs any FSBL for the ROM. STM32 header v2 with the authentication
 * extension (pk_idx, the slot's public key, hashes of all slot keys).
 * Payload, entry, load address and binary type come from the input image.
 * Service OP-TEE signs with any slot (0 to DBL_UNITKEY_SLOTS - 1) and any
 * image_version, picked by dbl-provision.
 * Stock OP-TEE with the user presence PTA signs slot 0, version 0 only,
 * after a button press within 30 s.
 * [in]  value[0].a  pk_idx (slot)
 * [in]  value[0].b  image_version
 * [in]  memref[1]   STM32 image (header v2)
 * [out] memref[2]   signed image, DBL_FSBL_HEADER_SIZE + padded payload
 * Stock errors
 *   TEE_ERROR_ACCESS_DENIED  slot or version not 0
 *   TEE_ERROR_TIMEOUT        no press
 *   TEE_ERROR_BUSY           button in use by another request
 */
#define DBL_UNITKEY_CMD_SIGN_FSBL	1

#define DBL_FSBL_HEADER_SIZE		0x200
#define DBL_FSBL_MAX			(512 * 1024)

/*
 * World public keys X || Y, W_s then W_c
 * [out] memref[0]  DBL_WORLDS * 64 bytes
 */
#define DBL_UNITKEY_CMD_GET_WORLD_PUBKEYS	2

/*
 * One TF-A certificate, template v1 (dbl_tbb.h)
 * [in]  value[0].a  DBL_TBB_* type
 * [in]  value[0].b  bits 0-7 slot (tkc, cfg), bits 8-15 DBL_WORLD_*
 *                   (tkc listed key, other types signer + kind)
 * [in]  memref[1]   manifest blob (cfg/content certs, else NONE/ignored)
 * [out] memref[2]   DER certificate, at most DBL_TBB_CERT_MAX bytes
 * [out] memref[3]   optional (or NONE), signature r || s, 64 bytes
 *                   (EEPROM rescue slots store only this)
 * Inputs come from TA keys or the verified manifest only,
 * tkc/tos-key/nt-key list W_s or W_c, cfg the manifest fw_config hash,
 * tos/nt the manifest image hashes of the FIP kind
 */
#define DBL_UNITKEY_CMD_SIGN_CERT	3


/*
 * One manifest per DBL release, signed by a built-in RSA-3072 key
 * (BR2_PACKAGE_DBL_MANIFEST_PUBKEYS), PKCS#1 v1.5 SHA-256.
 * Blob = manifest (DBL_MANIFEST_SIZE) || signature (DBL_MANIFEST_SIG_SIZE).
 * Integers little endian. Absent images carry a zero hash, tos-fw-extra2
 * carries SHA-256 of empty input (matches the build's FIP)
 */
#define DBL_MANIFEST_MAGIC		"DBLM"
#define DBL_MANIFEST_FORMAT		1
#define DBL_MANIFEST_FLAG_FACTORY	(1U << 0)	/* replace fip-factory */

struct dbl_manifest_fip {
	uint8_t tos_fw[32];
	uint8_t tos_fw_extra1[32];
	uint8_t tos_fw_extra2[32];
	uint8_t nt_fw[32];
};

struct dbl_manifest {
	char magic[4];
	uint8_t format;
	uint8_t flags;
	uint8_t reserved[2];
	uint32_t bl2_version;		/* STM32 header image_version */
	uint8_t bl2_sha256[32];		/* BL2 payload (header excluded),
					 * not used by the TA yet (FSBL
					 * updates: consent session) */
	uint8_t fw_config_sha256[32];	/* same in every FIP kind */
	struct dbl_manifest_fip fip[DBL_WORLDS];	/* stock, service */
	char release_id[32];		/* display only, NUL padded */
};

#define DBL_MANIFEST_SIZE		364
#define DBL_MANIFEST_SIG_SIZE		384
#define DBL_MANIFEST_BLOB_SIZE		(DBL_MANIFEST_SIZE + DBL_MANIFEST_SIG_SIZE)

#endif /* DBL_TEE_H */
