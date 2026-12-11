# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 Deadband Inc.
################################################################################
#
# dbl-tf-a-dtc
#
################################################################################

# Source only: TF-A builds libfdt from contrib/dtc, a git submodule missing
# from the release tarball (copied in by external.mk)
# Version = TF-A's submodule pin (v2.16.0: 8f48565e5cfe = v1.8.1)
DBL_TF_A_DTC_VERSION = 1.8.1
DBL_TF_A_DTC_SITE = https://www.kernel.org/pub/software/utils/dtc
DBL_TF_A_DTC_SOURCE = dtc-$(DBL_TF_A_DTC_VERSION).tar.xz
DBL_TF_A_DTC_LICENSE = GPL-2.0+ or BSD-2-Clause (libfdt)
DBL_TF_A_DTC_LICENSE_FILES = README.license BSD-2-Clause GPL
DBL_TF_A_DTC_INSTALL_TARGET = NO

$(eval $(generic-package))
