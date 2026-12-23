# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 Deadband Inc.
#
# Makefile fragment for parent repos consuming the dbl-buildroot submodule
#
# Parent Makefile minimal usage:
#
#   DBL_BR_OVERLAY  := overlay
#   DBL_BR_FRAGMENT := overlay/syncro-os.fragment
#   DBL_BR_FRAGMENT_DEBUG := overlay/syncro-os-debug.fragment  (optional)
#   include modules/dbl-buildroot/support/parent.mk
#
# Provides:
#   make build                        # nix build (hermetic release image)
#   make sdk                          # nix build .#sdk
#   make develop                      # nix develop
#   make update-dbl-buildroot         # bump submodule + propagate SHA
#   make update-dbl-buildroot REF=... # bump to a specific ref
#   make check-dbl-buildroot          # SHA pin drift check
#   make nix-overlays                 # build DBL_BR_NIX_ROOTFS_OVERLAYS attrs
#   make <anything-else>              # forwards to submodule Makefile with
#                                       BR2_EXTERNAL_EXTRA + CONFIG_FRAGMENT

DBL_BR_DIR      ?= modules/dbl-buildroot
DBL_BR_HELPERS  := $(DBL_BR_DIR)/support/parent
DBL_BR_OVERLAY  ?=
DBL_BR_FRAGMENT       ?=
DBL_BR_FRAGMENT_DEBUG ?=
# Resolve to absolute paths so the submodule's Makefile (running with
# cwd = $DBL_BR_DIR) sees correct locations.
REPO_ROOT       := $(CURDIR)
REF             ?= origin/main

# Requires `inputs.self.submodules = true` in the parent flake.nix (Nix 2.27+)
# to include the submodule files in the flake source
#
# NB: nix builds from committed state
# Edits only inside the submodule (parent tree clean) are dropped without warning
# For work in progress use the make path, or set to include the dirty submodule:
# DBL_BR_FLAKEREF='.?submodules=1'
DBL_BR_FLAKEREF ?= .

.PHONY: build sdk develop nix-lock update-dbl-buildroot check-dbl-buildroot

build:
	nix build '$(DBL_BR_FLAKEREF)'

sdk:
	nix build '$(DBL_BR_FLAKEREF)#sdk' --out-link result-sdk

develop:
	nix develop '$(DBL_BR_FLAKEREF)'

# Regenerate the project-local buildroot.lock (target sources)
# The toolchain SDK is reused from the submodule's cached build and is not generated here
# If used, a custom toolchain regenerates one from '#toolchain-lockfile' when needed
nix-lock:
	nix build '$(DBL_BR_FLAKEREF)#lockfile' --out-link $(REPO_ROOT)/.nix-lockfile
	cp -L $(REPO_ROOT)/.nix-lockfile $(REPO_ROOT)/buildroot.lock
	chmod +w $(REPO_ROOT)/buildroot.lock
	rm -f $(REPO_ROOT)/.nix-lockfile

update-dbl-buildroot:
	$(DBL_BR_HELPERS)/update.sh $(REF)

check-dbl-buildroot:
	$(DBL_BR_HELPERS)/check-pinned-shas.sh

# --- Submodule Makefile forwarder ---
# Any target not defined above forwards to the submodule's Makefile, with
# the parent's overlay + fragment injected. Empty DBL_BR_OVERLAY/_FRAGMENT
# disable the corresponding flag (so consumers without an overlay still work).
#
# OUTPUT_BASE points the submodule's output/dl/ccache trees at the parent
# repo root, so build artefacts live in the parent (not inside the submodule).
DBL_BR_FORWARD_FLAGS := OUTPUT_BASE=$(REPO_ROOT)
ifneq ($(strip $(DBL_BR_OVERLAY)),)
DBL_BR_FORWARD_FLAGS += BR2_EXTERNAL_EXTRA=$(REPO_ROOT)/$(DBL_BR_OVERLAY)
endif
ifneq ($(strip $(DBL_BR_FRAGMENT)),)
DBL_BR_FORWARD_FLAGS += CONFIG_FRAGMENT=$(REPO_ROOT)/$(DBL_BR_FRAGMENT)
endif
ifneq ($(strip $(DBL_BR_FRAGMENT_DEBUG)),)
DBL_BR_FORWARD_FLAGS += CONFIG_FRAGMENT_DEBUG=$(REPO_ROOT)/$(DBL_BR_FRAGMENT_DEBUG)
endif

# --- Nix-built rootfs overlays ---
# DBL_BR_NIX_ROOTFS_OVERLAYS: flake attrs that produce overlay dirs
# Store paths are stacked onto BR2_ROOTFS_OVERLAY for interactive image builds
#
# `make nix-overlays` builds overlays standalone; also a prerequisite of
# all/debug/release and lands at output/nix-overlays/<attr> as a symlink
#
# Raw Buildroot image targets (e.g. `make rootfs-ubifs`) skip this
# prerequisite and use whatever BR2_ROOTFS_OVERLAY is already in
# .config from the last all/debug build
DBL_BR_NIX_ROOTFS_OVERLAYS ?=
_DBL_BR_OVERLAY_OUT := $(REPO_ROOT)/output/nix-overlays
DBL_BR_OVERLAY_FLAG =

.PHONY: nix-overlays
nix-overlays:
	@mkdir -p $(_DBL_BR_OVERLAY_OUT)
	@for a in $(DBL_BR_NIX_ROOTFS_OVERLAYS); do \
	  nix build '$(DBL_BR_FLAKEREF)#'$$a --out-link $(_DBL_BR_OVERLAY_OUT)/$$a || exit $$?; \
	done

ifneq ($(strip $(DBL_BR_NIX_ROOTFS_OVERLAYS)),)
all debug release: nix-overlays
all debug release: DBL_BR_OVERLAY_FLAG = EXTRA_ROOTFS_OVERLAYS="$(foreach a,$(DBL_BR_NIX_ROOTFS_OVERLAYS),$(_DBL_BR_OVERLAY_OUT)/$(a))"
endif

%:
	$(MAKE) -C $(REPO_ROOT)/$(DBL_BR_DIR) $(DBL_BR_FORWARD_FLAGS) $(DBL_BR_OVERLAY_FLAG) $@
