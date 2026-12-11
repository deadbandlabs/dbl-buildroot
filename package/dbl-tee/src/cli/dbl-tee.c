// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 Deadband Inc.
/*
 * dbl-tee: client for the DBL early TAs
 *
 *   dbl-tee mode               "stock" or "consent" (build mode of OP-TEE)
 *   dbl-tee deviceid-pubkey    DeviceID public key, hex SEC1 uncompressed
 *   dbl-tee attest NONCE_HEX   hex r||s (P-384) over SHA-384(prefix || nonce)
 *
 * unitkey TA (TF-A certificates, template v1, dbl_tbb.h):
 *   dbl-tee unitkey-pubkeys    slot public keys, one hex X||Y per line
 *   dbl-tee world-pubkeys      W_s then W_c, hex X||Y per line
 *   dbl-tee sign-fsbl PK_IDX IMAGE_VERSION IN OUT
 *                              STM32 image signed with slot PK_IDX.
 *                              Stock OP-TEE takes 0 0 only and waits for
 *                              a button press
 *   dbl-tee sign-cert TYPE WORLD SLOT MANIFEST|- OUT
 *                              TF-A certificate (DER), TYPE tkc|cfg|tos-key|
 *                              tos|nt-key|nt, WORLD stock|service, SLOT signs
 *                              tkc/cfg, cfg/tos/nt need the manifest blob.
 *                              Prints the signature r||s (hex)
 *
 * OP-TEE without the consent TA reports stock
 */
#include <dbl_tbb.h>
#include <dbl_tee.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tee_client_api.h>
#include <unistd.h>

static const TEEC_UUID consent_uuid = DBL_CONSENT_UUID;
static const TEEC_UUID deviceid_uuid = DBL_DEVICEID_UUID;
static const TEEC_UUID unitkey_uuid = DBL_UNITKEY_UUID;

static void print_hex(const uint8_t *buf, size_t len)
{
	for (size_t i = 0; i < len; i++)
		printf("%02x", buf[i]);
	printf("\n");
}

static int nibble(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

static int parse_hex(const char *s, uint8_t *out, size_t max, size_t *len)
{
	size_t n = strlen(s);

	if (!n || n % 2 || n / 2 > max)
		return -1;
	for (size_t i = 0; i < n / 2; i++) {
		int hi = nibble(s[2 * i]);
		int lo = nibble(s[2 * i + 1]);

		if (hi < 0 || lo < 0)
			return -1;
		out[i] = hi << 4 | lo;
	}
	*len = n / 2;
	return 0;
}

/*
 * Opens a session to uuid, runs cmd. A memref param's size after the call
 * is the TA's output size, refused if larger than the buffer given.
 * Returns 0, 1 on error (printed) or -1 if the TA does not exist.
 */
static int invoke(const TEEC_UUID *uuid, uint32_t cmd, TEEC_Operation *op,
		  const char *what)
{
	TEEC_Context ctx;
	TEEC_Session sess;
	size_t max[TEEC_CONFIG_PAYLOAD_REF_COUNT] = { };
	uint32_t origin = 0;
	TEEC_Result res = TEEC_InitializeContext(NULL, &ctx);

	for (int i = 0; i < TEEC_CONFIG_PAYLOAD_REF_COUNT; i++)
		max[i] = op->params[i].tmpref.size;
	if (res == TEEC_SUCCESS) {
		res = TEEC_OpenSession(&ctx, &sess, uuid, TEEC_LOGIN_PUBLIC,
				       NULL, NULL, &origin);
		if (res == TEEC_SUCCESS) {
			res = TEEC_InvokeCommand(&sess, cmd, op, &origin);
			TEEC_CloseSession(&sess);
		} else if (res == TEEC_ERROR_ITEM_NOT_FOUND) {
			TEEC_FinalizeContext(&ctx);
			return -1;
		}
		TEEC_FinalizeContext(&ctx);
	}
	if (res != TEEC_SUCCESS) {
		fprintf(stderr, "dbl-tee: %s: 0x%08x\n", what, res);
		return 1;
	}
	for (int i = 0; i < TEEC_CONFIG_PAYLOAD_REF_COUNT; i++) {
		uint32_t t = TEEC_PARAM_TYPE_GET(op->paramTypes, i);

		if ((t == TEEC_MEMREF_TEMP_OUTPUT || t == TEEC_MEMREF_TEMP_INOUT) &&
		    op->params[i].tmpref.size > max[i]) {
			fprintf(stderr, "dbl-tee: %s: TA output %zu > %zu bytes\n",
				what, op->params[i].tmpref.size, max[i]);
			return 1;
		}
	}
	return 0;
}

/* Runs a command with one output memref of exactly len bytes, prints it as
 * hex, line bytes per line */
static int print_out(const TEEC_UUID *uuid, uint32_t cmd, size_t len,
		     size_t line, const char *what)
{
	uint8_t buf[DBL_UNITKEY_SLOTS * 64];
	TEEC_Operation op = { };
	int ret = 0;

	op.paramTypes = TEEC_PARAM_TYPES(TEEC_MEMREF_TEMP_OUTPUT, TEEC_NONE,
					 TEEC_NONE, TEEC_NONE);
	op.params[0].tmpref.buffer = buf;
	op.params[0].tmpref.size = len;
	ret = invoke(uuid, cmd, &op, what);
	if (ret)
		return 1;
	if (op.params[0].tmpref.size != len) {
		fprintf(stderr, "dbl-tee: %s: TA returned %zu bytes, expected %zu\n",
			what, op.params[0].tmpref.size, len);
		return 1;
	}
	for (size_t i = 0; i < len; i += line)
		print_hex(buf + i, line);
	return 0;
}

static int cmd_mode(void)
{
	TEEC_Operation op = { };
	int ret = 0;

	op.paramTypes = TEEC_PARAM_TYPES(TEEC_VALUE_OUTPUT, TEEC_NONE,
					 TEEC_NONE, TEEC_NONE);
	ret = invoke(&consent_uuid, DBL_CONSENT_CMD_GET_MODE, &op, "get mode");
	if (ret < 0) {
		fprintf(stderr, "dbl-tee: no consent TA\n");
		printf("stock\n");
		return 0;
	}
	if (ret)
		return 1;
	printf("%s\n", op.params[0].value.a == DBL_MODE_CONSENT ?
	       "consent" : "stock");
	return 0;
}

static int cmd_attest(const char *nonce_hex)
{
	uint8_t nonce[DBL_ATTEST_NONCE_MAX] = { };
	uint8_t sig[DBL_DEVICEID_SIG_SIZE] = { };
	size_t nonce_len = 0;
	TEEC_Operation op = { };

	if (parse_hex(nonce_hex, nonce, sizeof(nonce), &nonce_len)) {
		fprintf(stderr, "dbl-tee: nonce: 1-%d bytes as hex\n",
			DBL_ATTEST_NONCE_MAX);
		return 2;
	}
	op.paramTypes = TEEC_PARAM_TYPES(TEEC_MEMREF_TEMP_INPUT,
					 TEEC_MEMREF_TEMP_OUTPUT,
					 TEEC_NONE, TEEC_NONE);
	op.params[0].tmpref.buffer = nonce;
	op.params[0].tmpref.size = nonce_len;
	op.params[1].tmpref.buffer = sig;
	op.params[1].tmpref.size = sizeof(sig);
	if (invoke(&deviceid_uuid, DBL_DEVICEID_CMD_ATTEST, &op, "attest"))
		return 1;
	print_hex(sig, op.params[1].tmpref.size);
	return 0;
}

static int parse_u32(const char *s, uint32_t *v)
{
	char *end = NULL;
	unsigned long long n = 0;

	if (*s < '0' || *s > '9')
		return -1;
	errno = 0;
	n = strtoull(s, &end, 0);
	if (errno || *end || n > UINT32_MAX)
		return -1;
	*v = n;
	return 0;
}

/* Removes a partial output file on error */
static int write_file(const char *path, const void *buf, size_t len)
{
	FILE *f = fopen(path, "wb");
	int err = 0;

	if (!f) {
		perror(path);
		return 1;
	}
	if (fwrite(buf, 1, len, f) != len)
		err = 1;
	if (fclose(f))
		err = 1;
	if (err) {
		perror(path);
		unlink(path);
	}
	return err;
}

/* reads whole file up to max bytes into a new buffer, caller frees */
static uint8_t *read_file(const char *path, size_t max, size_t *len)
{
	uint8_t *buf = malloc(max + 1);
	FILE *f = NULL;

	if (!buf) {
		fprintf(stderr, "dbl-tee: out of memory\n");
		return NULL;
	}
	f = fopen(path, "rb");
	if (!f) {
		perror(path);
		free(buf);
		return NULL;
	}
	*len = fread(buf, 1, max + 1, f);
	if (ferror(f) || *len > max) {
		if (ferror(f))
			perror(path);
		else
			fprintf(stderr, "dbl-tee: %s larger than %zu bytes\n",
				path, max);
		fclose(f);
		free(buf);
		return NULL;
	}
	fclose(f);
	return buf;
}

static int cmd_sign_fsbl(const char *idx_s, const char *ver_s,
			 const char *in_path, const char *out_path)
{
	size_t out_max = DBL_FSBL_MAX + 32;
	uint8_t *out = malloc(out_max);
	uint8_t *in = NULL;
	TEEC_Operation op = { };
	uint32_t idx = 0;
	uint32_t ver = 0;
	size_t in_len = 0;
	int ret = 1;

	if (parse_u32(idx_s, &idx) || idx >= DBL_UNITKEY_SLOTS ||
	    parse_u32(ver_s, &ver)) {
		fprintf(stderr, "dbl-tee: PK_IDX 0-%d, IMAGE_VERSION u32\n",
			DBL_UNITKEY_SLOTS - 1);
		ret = 2;
		goto out;
	}
	in = read_file(in_path, DBL_FSBL_MAX, &in_len);
	if (!in || !out)
		goto out;
	op.paramTypes = TEEC_PARAM_TYPES(TEEC_VALUE_INPUT,
					 TEEC_MEMREF_TEMP_INPUT,
					 TEEC_MEMREF_TEMP_OUTPUT, TEEC_NONE);
	op.params[0].value.a = idx;
	op.params[0].value.b = ver;
	op.params[1].tmpref.buffer = in;
	op.params[1].tmpref.size = in_len;
	op.params[2].tmpref.buffer = out;
	op.params[2].tmpref.size = out_max;
	ret = invoke(&unitkey_uuid, DBL_UNITKEY_CMD_SIGN_FSBL, &op,
		     "sign fsbl") ? 1 : 0;
	if (!ret)
		ret = write_file(out_path, out, op.params[2].tmpref.size);
out:
	free(in);
	free(out);
	return ret;
}

static const char *const cert_types[] = {
	[DBL_TBB_TKC] = "tkc",
	[DBL_TBB_CFG] = "cfg",
	[DBL_TBB_TOS_KEY] = "tos-key",
	[DBL_TBB_TOS] = "tos",
	[DBL_TBB_NT_KEY] = "nt-key",
	[DBL_TBB_NT] = "nt",
};

static int cmd_sign_cert(const char *type_s, const char *world_s,
			 const char *slot_s, const char *manifest_path,
			 const char *out_path)
{
	uint8_t der[DBL_TBB_CERT_MAX] = { };
	uint8_t rs[64] = { };
	uint8_t *blob = NULL;
	TEEC_Operation op = { };
	uint32_t type = 0;
	uint32_t world = 0;
	uint32_t slot = 0;
	size_t blob_len = 0;
	int ret = 1;

	for (type = 1; type <= DBL_TBB_TYPES; type++)
		if (!strcmp(type_s, cert_types[type]))
			break;
	if (!strcmp(world_s, "stock"))
		world = DBL_WORLD_STOCK;
	else if (!strcmp(world_s, "service"))
		world = DBL_WORLD_SERVICE;
	else
		world = DBL_WORLDS;
	if (type > DBL_TBB_TYPES || world >= DBL_WORLDS ||
	    parse_u32(slot_s, &slot) || slot >= DBL_UNITKEY_SLOTS) {
		fprintf(stderr, "dbl-tee: TYPE tkc|cfg|tos-key|tos|nt-key|nt, "
			"WORLD stock|service, SLOT 0-%d\n",
			DBL_UNITKEY_SLOTS - 1);
		return 2;
	}
	if (strcmp(manifest_path, "-")) {
		blob = read_file(manifest_path, DBL_MANIFEST_BLOB_SIZE,
				 &blob_len);
		if (!blob)
			return 1;
	}
	op.paramTypes = TEEC_PARAM_TYPES(TEEC_VALUE_INPUT,
					 blob ? TEEC_MEMREF_TEMP_INPUT :
					 TEEC_NONE,
					 TEEC_MEMREF_TEMP_OUTPUT,
					 TEEC_MEMREF_TEMP_OUTPUT);
	op.params[0].value.a = type;
	op.params[0].value.b = slot | world << 8;
	op.params[1].tmpref.buffer = blob;
	op.params[1].tmpref.size = blob_len;
	op.params[2].tmpref.buffer = der;
	op.params[2].tmpref.size = sizeof(der);
	op.params[3].tmpref.buffer = rs;
	op.params[3].tmpref.size = sizeof(rs);
	ret = invoke(&unitkey_uuid, DBL_UNITKEY_CMD_SIGN_CERT, &op,
		     "sign cert") ? 1 : 0;
	if (!ret && op.params[3].tmpref.size != sizeof(rs)) {
		fprintf(stderr, "dbl-tee: sign cert: no signature from TA\n");
		ret = 1;
	}
	if (!ret)
		ret = write_file(out_path, der, op.params[2].tmpref.size);
	if (!ret)
		print_hex(rs, sizeof(rs));
	free(blob);
	return ret;
}

int main(int argc, char *argv[])
{
	if (argc == 2 && !strcmp(argv[1], "mode"))
		return cmd_mode();
	if (argc == 2 && !strcmp(argv[1], "deviceid-pubkey"))
		return print_out(&deviceid_uuid, DBL_DEVICEID_CMD_GET_PUBKEY,
				 DBL_DEVICEID_PUBKEY_SIZE,
				 DBL_DEVICEID_PUBKEY_SIZE, "get pubkey");
	if (argc == 3 && !strcmp(argv[1], "attest"))
		return cmd_attest(argv[2]);
	if (argc == 2 && !strcmp(argv[1], "unitkey-pubkeys"))
		return print_out(&unitkey_uuid, DBL_UNITKEY_CMD_GET_PUBKEYS,
				 DBL_UNITKEY_SLOTS * 64, 64, "get pubkeys");
	if (argc == 6 && !strcmp(argv[1], "sign-fsbl"))
		return cmd_sign_fsbl(argv[2], argv[3], argv[4], argv[5]);
	if (argc == 2 && !strcmp(argv[1], "world-pubkeys"))
		return print_out(&unitkey_uuid, DBL_UNITKEY_CMD_GET_WORLD_PUBKEYS,
				 DBL_WORLDS * 64, 64, "get world pubkeys");
	if (argc == 7 && !strcmp(argv[1], "sign-cert"))
		return cmd_sign_cert(argv[2], argv[3], argv[4], argv[5],
				     argv[6]);

	fprintf(stderr,
		"usage: dbl-tee mode\n"
		"       dbl-tee deviceid-pubkey\n"
		"       dbl-tee attest NONCE_HEX\n"
		"       dbl-tee unitkey-pubkeys\n"
		"       dbl-tee world-pubkeys\n"
		"       dbl-tee sign-fsbl PK_IDX IMAGE_VERSION IN OUT\n"
		"       dbl-tee sign-cert TYPE WORLD SLOT MANIFEST|- OUT\n");
	return 2;
}
