# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 Deadband Inc.
################################################################################
#
# dbl-tee
#
################################################################################

DBL_TEE_VERSION = 1
DBL_TEE_SITE = $(DBL_TEE_PKGDIR)/src
DBL_TEE_SITE_METHOD = local
DBL_TEE_SOURCE =
DBL_TEE_LICENSE = GPL-2.0-or-later
DBL_TEE_DEPENDENCIES = optee-client

define DBL_TEE_BUILD_CMDS
	$(TARGET_CC) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) -Wall -Wextra \
		-I$(@D)/ta/dbl_include -o $(@D)/dbl-tee $(@D)/cli/dbl-tee.c -lteec
endef

define DBL_TEE_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/dbl-tee $(TARGET_DIR)/usr/bin/dbl-tee
endef

ifeq ($(BR2_PACKAGE_DBL_TEE),y)
# Same unitkey UUID in stock and programmer OP-TEE = same keys
DBL_TEE_TAS = dbl_consent dbl_deviceid dbl_unitkey
DBL_TEE_TA_DIR = $(DBL_TEE_PKGDIR)/src/ta

# Parent TAs: each dir lands in OP-TEE ta/<basename>, next to dbl_include
DBL_TEE_EXTRA_TA_DIRS = $(patsubst %/,%,$(call qstrip,$(BR2_PACKAGE_DBL_TEE_EXTRA_TA_DIRS)))
DBL_TEE_EXTRA_TAS = $(notdir $(DBL_TEE_EXTRA_TA_DIRS))

# UUID from a TA dir's user_ta.mk, empty if missing
dbl-tee-uuid = $(shell sed -n 's/^user-ta-uuid := //p' $(1)/user_ta.mk 2>/dev/null)

ifeq ($(BR_BUILDING),y)
$(foreach d,$(DBL_TEE_EXTRA_TA_DIRS),$(if $(call dbl-tee-uuid,$(d)),,\
	$(error BR2_PACKAGE_DBL_TEE_EXTRA_TA_DIRS: no user-ta-uuid in $(d)/user_ta.mk)))
$(foreach ta,$(sort $(DBL_TEE_EXTRA_TAS)),\
	$(if $(filter $(ta),dbl_include $(DBL_TEE_TAS)),\
		$(error BR2_PACKAGE_DBL_TEE_EXTRA_TA_DIRS: $(ta) clashes with a DBL TA dir))\
	$(if $(filter-out 1,$(words $(filter $(ta),$(DBL_TEE_EXTRA_TAS)))),\
		$(error BR2_PACKAGE_DBL_TEE_EXTRA_TA_DIRS: two dirs named $(ta))))
endif

# Manifest public keys for the unitkey TA (dbl_include/dbl_manifest_keys.h)
DBL_TEE_MANIFEST_PUBKEYS = $(or $(call qstrip,$(BR2_PACKAGE_DBL_MANIFEST_PUBKEYS)),\
	$(BR2_EXTERNAL_DBL_MP13X_PATH)/board/myc-yf135/insecure-test-key/insecure-test-key.crt)

define OPTEE_OS_DBL_TEE_COPY_TAS
	cp -r --no-preserve=mode $(DBL_TEE_TA_DIR)/dbl_include $(addprefix $(DBL_TEE_TA_DIR)/,$(DBL_TEE_TAS)) \
		$(DBL_TEE_EXTRA_TA_DIRS) $(@D)/ta/
	$(DBL_TEE_PKGDIR)/manifest-keys.sh $(HOST_DIR)/bin/openssl $(DBL_TEE_MANIFEST_PUBKEYS) \
		> $(@D)/ta/dbl_include/dbl_manifest_keys.h
endef
OPTEE_OS_DEPENDENCIES += host-openssl
OPTEE_OS_PRE_BUILD_HOOKS += OPTEE_OS_DBL_TEE_COPY_TAS
OPTEE_OS_MAKE_OPTS += \
	CFG_TA_MBEDTLS_SELF_TEST=n \
	CFG_IN_TREE_EARLY_TAS="$(strip \
		$(foreach ta,$(DBL_TEE_TAS),$(ta)/$(call dbl-tee-uuid,$(DBL_TEE_TA_DIR)/$(ta))) \
		$(foreach d,$(DBL_TEE_EXTRA_TA_DIRS),$(notdir $(d))/$(call dbl-tee-uuid,$(d))))"
endif

$(eval $(generic-package))
