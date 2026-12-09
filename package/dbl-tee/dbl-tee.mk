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
DBL_TEE_TAS = dbl_consent dbl_deviceid
# Unit keys only exist in the consent session OP-TEE
ifeq ($(BR2_PACKAGE_DBL_CONSENT_BOOT),y)
DBL_TEE_TAS += dbl_unitkey
endif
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

define OPTEE_OS_DBL_TEE_COPY_TAS
	cp -r $(DBL_TEE_TA_DIR)/dbl_include $(addprefix $(DBL_TEE_TA_DIR)/,$(DBL_TEE_TAS)) \
		$(DBL_TEE_EXTRA_TA_DIRS) $(@D)/ta/
endef
OPTEE_OS_PRE_BUILD_HOOKS += OPTEE_OS_DBL_TEE_COPY_TAS
OPTEE_OS_MAKE_OPTS += \
	CFG_TA_MBEDTLS_SELF_TEST=n \
	CFG_IN_TREE_EARLY_TAS="$(strip \
		$(foreach ta,$(DBL_TEE_TAS),$(ta)/$(call dbl-tee-uuid,$(DBL_TEE_TA_DIR)/$(ta))) \
		$(foreach d,$(DBL_TEE_EXTRA_TA_DIRS),$(notdir $(d))/$(call dbl-tee-uuid,$(d))))"
endif

$(eval $(generic-package))
