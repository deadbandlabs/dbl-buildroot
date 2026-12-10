# Security policy

## Reporting security vulnerabilities

Please do not open public GitHub issues for security vulnerabilities. Use one of the following channels instead:

1. GitHub private vulnerability reporting (preferred): use the "Report a vulnerability" button on the Security tab.
1. Email: `security@deadband.dev`.

Please include the following where it applies:

- A description of the vulnerability.
- The affected components, such as the kernel, U-Boot, TF-A, OP-TEE, the board configuration, or the Nix build.
- The steps to reproduce it, if applicable.
- A proposed fix, which is optional.

The project aims to acknowledge a report within 7 business days, to provide an initial assessment of severity, affected components, and reproducibility within 14 business days, and to coordinate disclosure on a 90-day timeline from the initial report, or sooner once a fix is available.

If a report stalls on the maintainers' end, you are free to disclose after the 90-day window. The maintainers will work with you on extensions for complex hardware-level issues, such as secure boot or OTP, where coordination with upstream projects (TF-A, OP-TEE) or silicon vendors is required.

## Scope

The project accepts reports for anything actionable in this repository:

- The Buildroot external tree configuration, device tree patches, and board-level customizations.
- The Nix build setup and `buildroot.lock` / `toolchain.lock` integrity.

A request to update a pinned upstream component (Linux, U-Boot, TF-A, OP-TEE, or RAUC) to resolve a known vulnerability can be filed as a regular GitHub issue, as a general update request.

## Security updates

This project tracks upstream LTS releases through Buildroot 2025.02.y (LTS). All component versions are pinned in the defconfig and locked in `buildroot.lock` (and the toolchain in `toolchain.lock`) with SHA-256 checksums. Updates are applied manually when a new Buildroot LTS point release is available and tested.

| Component | Version | Info |
|-----------|---------|--------|
| Buildroot | 2025.02.y (LTS) | [CHANGES](https://gitlab.com/buildroot.org/buildroot/-/blob/2025.02/CHANGES) |
| Linux kernel | 6.12.112 (LTS) | pinned in defconfig `BR2_LINUX_KERNEL_CUSTOM_VERSION_VALUE`; toolchain headers pinned to match (`BR2_DEFAULT_KERNEL_VERSION`) |
| U-Boot | 2026.07 | pinned in defconfig `BR2_TARGET_UBOOT_CUSTOM_VERSION_VALUE` |
| TF-A | lts-v2.14.10 (LTS) | pinned in defconfig `BR2_TARGET_ARM_TRUSTED_FIRMWARE_CUSTOM_TARBALL_LOCATION` |
| OP-TEE | 4.11.0 | pinned in defconfig `BR2_TARGET_OPTEE_OS_CUSTOM_TARBALL_LOCATION` |

Hashes for versions pinned past the Buildroot release: `nix/source-hashes.nix`.

When a fix is available for a vulnerability in a pinned upstream component, the maintainers bump the pin and release promptly.

Downstream consumers that use this repository as a submodule should bump the submodule pointer to receive updates. Use `make update-dbl-buildroot` to advance to the latest `main`, or `make update-dbl-buildroot REF=v1.2.3` to pin a specific tag or SHA. This target keeps the submodule, the pre-commit hooks, and the CI workflow pins in sync.

## Recommendations for users

1. Pin releases. For production, pin a specific commit SHA or tag.
1. Monitor upstream. Subscribe to the security mailing lists for Linux, U-Boot, TF-A, and OP-TEE.
1. Review changes. Before pulling updates, review the commit history and the Buildroot release notes.
1. Test on hardware. Validate updates on your board before deploying to production.

## Hardware security

The STM32MP135 SoC supports different hardware security features depending on the variant.

| | STM32MP135F | STM32MP135D |
|---|---|---|
| ROM secure boot (signed FSBL, key hash in OTP) | yes | no |
| SAES hardware unique key (OP-TEE secure storage, unit and DeviceID keys) | yes | no (common all-zero HUK) |
| Verified-boot (`BR2_PACKAGE_DBL_VERIFIED_BOOT`) | full support with signed FSBL and fused key hash | integrity only (tampering is detected, FSBL and FIP can be rewritten successfully by root) |

The built variant is chosen with `BR2_PACKAGE_DBL_SOC_STM32MP135D` (default) or `BR2_PACKAGE_DBL_SOC_STM32MP135F`. If `BR2_PACKAGE_DBL_VERIFIED_BOOT` is
selected with a 135D build, a warning will be printed. Neither OTP fusing nor ROM secure boot is enabled by default.

Verified-boot builds build TF-A with Trusted Board Boot (`TRUSTED_BOARD_BOOT`), but the root of trust only takes effect once the FSBL is signed and the key hash is fused in OTP. Enabling these features requires an understanding of the OTP and fuse implications (fuse programming is permanent), secure key management (ECDSA keys for the boot chain), and testing with secure boot enabled in all variants (release, debug, etc). Consult the ST documentation and the TF-A and OP-TEE security guidelines before enabling it.

## Signing keys

Builds sign with **public, insecure test keys**. See `board/myc-yf135/insecure-test-key/README.md` for what they cover and how parent projects set their own keys and re-sign release images.

ROM and TF-A on this platform can only verify ECDSA P-256. With dbl-buildroot, all usage of P-256 keys is per-unit, derived in the unitkey TA (`package/dbl-tee`). A unit's TA signs its TF-A certificates (and its FSBL, in a consent session) for a release manifest signed by a key in `BR2_PACKAGE_DBL_MANIFEST_PUBKEYS`. Fleet-wide keys are RSA-3072 (FIT, RAUC, sysext, release manifests) or P-384 (DeviceID CA).

Per-unit provisioning (consent session, `dbl-provision`) signs the unit's FSBL and FIPs and writes the SOM EEPROM (`board/myc-yf135/dbl-bootid.toml`, layout v2). The EEPROM holds only the signatures of the unit's certificates, allowing a host to rebuild a bootable FSBL and FIP from the EEPROM and a published release (`support/verified-boot/dbl_rescue.py`).

## Safe harbour and acknowledgements

The project welcomes good-faith security research. Report what you find, and the maintainers will work with you to fix it. You will be credited in any resulting security advisory unless you would rather stay anonymous.

Please test only against your own devices and builds, rather than against someone else's deployed hardware, avoid destroying data or violating privacy, and give the maintainers a chance to fix an issue before going public. The maintainers can speak only for themselves; anyone shipping this in their own products retains their own rights.
