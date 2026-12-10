# INSECURE test key: public, do not trust

The private key in this directory is public. Anyone can sign with it. A device that trusts it accepts images from anyone.

This key is used for reproducible builds and signed-image tests in this repository and in CI. Each build signs the rootfs FIT and the TF-A Trusted Board Boot certificates with these keys, and uses this certificate as the default RAUC keyring. A parent config must set its own keys, see Parent Projects below.

- `insecure-test-key.key`: RSA-3072 private key (FIT, RAUC, manifests)
- `insecure-test-key.crt`: self-signed certificate, `CN=dbl-INSECURE-test-key-DO-NOT-TRUST`
  - additionally the default manifest key of the unitkey TA (`BR2_PACKAGE_DBL_MANIFEST_PUBKEYS`)
- `insecure-tbb-key.pem`: ECDSA P-256 private key for the build's TF-A TBB certificates (units replace them with their own per-unit key, see dbl-tee)
- `insecure-deviceid-ca.key`, `insecure-deviceid-ca.crt`: P-384 DeviceID CA, self-signed, `CN=dbl-INSECURE-test-deviceid-ca` (`support/verified-boot/dbl_deviceid.py`)

U-Boot names the verifying key at boot. A test-signed image shows `sha256,rsa3072:insecure-test-key+` in the boot log.

## Parent Projects

Parent projects using dbl-buildroot must ship their own keys if verified boot is used. Set in the parent fragment:

- `BR2_PACKAGE_DBL_FIT_PUBKEYS`: FIT certificates. List two (primary and backup) to accept either. U-Boot uses `required-mode = "any"`.
  - Images built here are test-signed. Re-sign with `sign-rootimg.sh` (with `images/u-boot.dtb`) before release. The script supports PKCS#11.
- `BR2_PACKAGE_DBL_RAUC_KEYRING`: RAUC keyring. List one or more certificates.
- `BR2_PACKAGE_DBL_VERITY_SIG_CERTS`: certificates for signed sysext images.
- `BR2_PACKAGE_DBL_MANIFEST_PUBKEYS`: manifest certificates (RSA-3072). The unitkey TA signs FSBLs and TF-A certificates only for manifests signed by one of these public keys (`support/verified-boot/dbl_manifest.py`).

TBB certificates are per-unit for closed units, with the unitkey TA signing with the unit's keys (template v1, `support/verified-boot/dbl_tbb_cert.py`).

Do not list this certificate in a parent project release build.
