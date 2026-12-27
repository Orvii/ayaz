# First Ayaz release: readiness notes

Tracking: [Ayaz #11](https://github.com/Orvii/ayaz/issues/11).

## What the tag gate does

The workflow validates the trigger's tag ref and event SHA against the checked-out
commit, then requires the tag to be `v<CMake project VERSION>` and the commit to
be reachable from fetched `origin/main`. This happens before signing or changing
the local `main` used by Flatpak Builder. At base `0b0adfa`, the matching tag
name is `v0.7.3`, not the historical `v0.6.1-ayaz.1`; recheck at the approved
release commit. A matching name alone does not authorize a release. The gate
does not verify a cryptographic tag signature or guard against changes to the
workflow on an untrusted tag. Restrict creation, movement and deletion of `v*`
tags and use an approved, protected publishing path.

Local regression (does not run the release):

```sh
PYTHONDONTWRITEBYTECODE=1 python3 -m unittest discover -s tests -p 'release_workflow_test.py' -v
```

## Outstanding decisions before tagging

| Item | Recommendation |
| --- | --- |
| Notes | Write a version-specific Ayaz release note covering the native launcher, Flatpak-only availability, updates, migration and known limitations. Publish that file, not the inherited `CHANGELOG.md`; fail before signing if the version's note is absent. |
| Signing | Require a pinned, independently published fingerprint for public stable releases and fail closed if signing is unavailable or the key is not approved. Document signature and checksum verification. Decide explicit internal/unsigned policy separately. The current workflow still permits unsigned releases, and a checksum downloaded from the same release is not an authenticity check. |
| Updates | Keep in-app self-update disabled. Document manual verified Flatpak bundle installs for now; consider automatic updates only when a maintained signed Flatpak remote (with key rotation and update/rollback tests) or another explicitly supported and tested channel exists. |
| Native package names | Arch `pkgname` and Nix `pname` still say `nightcap`; CPack defaults to `mocktail` with Nightcap vendor/contact/homepage. Rename and test developer packaging if it remains supported, or explicitly defer it as a non-distributed path. Keep the executable and shared-data paths stable unless an independent migration changes them. |
| App ID migration | Test a fresh install and a parallel install alongside Nightcap using disposable profiles. Document safe copies (e.g., explicitly tested user configuration), what must not be copied (credentials/session data), and when a new sign-in is needed. Keep the old profile intact. Branch removal and archiving require separate approval. |

## License packaging (source inspection only)

- The repository supplies Apache-2.0 `LICENSE`; Ayaz AppStream metadata declares
  Apache-2.0 for the project and CC0-1.0 for the metadata. Those declarations
  do not put the license text into the Flatpak.
- Arch explicitly copies the root license. Nix declares `asl20`, and CPack
  references `CPACK_RESOURCE_FILE_LICENSE` and has an RPM license field. Verify
  installed package contents rather than assuming metadata embeds the text.
- The Flatpak's CMake install explicitly installs notices for QuickJS-ng and,
  when applicable, SMAA, OpenXR-SDK and jsoncpp. No explicit CMake/Flatpak rule
  installs the root `LICENSE`. Before public distribution, install it in the
  Ayaz module, inventory licenses and notices of the actual bundled files
  (including the vendored linker and packaged artwork where applicable), and
  assert their presence in the exported bundle. Preserve upstream notices and
  attribution. This review does not certify license compliance.
