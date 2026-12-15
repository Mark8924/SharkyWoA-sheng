# Release packaging

Run **Release packaging** on the intended commit with a tag such as `v1.9.3`. The default dispatch builds a workflow artifact using a disposable signing certificate. Never distribute a dry run as an update. It uses a different test certificate.

For a release, configure both repository secrets as base64 of the complete unencrypted PEM files, including their headers and footers. Use `WINSHENG_SIGN_CERT_PEM` for the canonical WinShengTest2026 certificate and `WINSHENG_SIGN_KEY_PEM` for the matching RSA key. The signing step checks the key pair and the SHA-256 of the DER certificate. Only the final job needs the key. Give `SUBMODULES_TOKEN` read access if submodules require authentication.

* Pushing a `v*` tag builds and signs a draft. Manual dispatch with `publish_release` creates a draft unless `draft` is cleared. Publish a draft from GitHub Releases after reviewing its notes and assets.
* `base_blobs_tag` selects a trusted installer with a `SharkyWoA-sheng/dist/SHA256SUMS.txt` manifest. Only allowlisted static files are reused. Turning off `rebuild_uefi` also reuses the three images, three FDs and dualboot shim.
* The workflow uses the checked-in submodule revisions. The upstream UEFI recipe clones the moving `sheng` branch. Identical assembly inputs, certificate, source revision and toolchain produce a deterministic archive. Independent source builds may differ.

## Local checks

Use a recursive checkout with Python 3.9+, PyYAML for workflow tests, OpenSSL, osslsigncode and LLVM (Clang, lld-link and llvm-dlltool). Camera and Audio also require the merged Windows SDK and ARM64 WDK tree. Set `WDK_ROOT` to its `c` directory containing `Include` and `Lib`. The macOS default is `~/.winsheng_wdk/c`. The Ubuntu runner provisions the NuGet packages in `.github/scripts/install_arm64_kit.sh`.

```sh
python3 -m unittest discover -s tests
work=$(mktemp -d)
python3 scripts/build_all_drivers.py --with-tools --dist-dir "$work/dist" --cert-dir "$work/cert"
python3 scripts/assemble_release.py --help
```

Use the same certificate directory for assembly. For a disposable build, supply `--expected-cert-sha256` with the SHA-256 of `winsheng_test.cer`. Assembly signs all project PEs, rebuilds every project catalog, preserves the Microsoft Wi-Fi catalog and checks the complete package twice. A change to the Microsoft publisher certificate requires reviewing the new signed catalog and updating its pin.

The `verified-installer` artifact contains the zip, its checksum and the bilingual release body. Check the zip with `shasum -a 256 -c *.zip.sha256`. Delete the temporary build directory and disposable key when done.
