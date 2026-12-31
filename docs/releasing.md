# Releasing

Pushing a tag such as `v0.2.0` runs `.github/workflows/release.yml`. It builds `Bloodym.app` on a GitHub Mac, signs it with a Developer ID, has Apple notarize it, and attaches `Bloodym.dmg`, its checksum and the FFmpeg source code, which its license asks for, to a draft GitHub release. The tag sets the version number.

```sh
git tag v0.2.0
git push origin v0.2.0
```

Before tagging, run `scripts/live-check` on your own connection: it plays a real song. `CODESIGN_IDENTITY="Developer ID Application" scripts/test-update` tries an update with your real signature.

Only people who can write to the repository see the draft. Download the image, try it, edit the notes, then publish:

```sh
gh release edit v0.2.0 --draft=false
```

Publishing is what offers the update to everyone who has the Mac app. The release must be the latest one, not a pre-release, and must contain a file named `Bloodym.dmg`. The Linux app points to the release page once it holds the `.deb` or AppImage that fits the computer and the way it was installed, so publish only after the Linux jobs have added all four files. Keep the same Developer ID team and bundle identifier, because installed apps refuse an update from another signer.

Then set `version` in `Casks/bloodym.rb` to the new version and `sha256` to the sum in `Bloodym.dmg.sha256`, or Homebrew keeps installing the old one.

## One-time setup

In the GitHub repository, open **Settings → Environments** and create an environment named `release`. Add yourself as a required reviewer and allow only `v*` tags to deploy, so that nobody else can start a signed build. Then add these environment secrets:

| Secret | Value |
| --- | --- |
| `MACOS_CERTIFICATE` | The Developer ID Application certificate with its private key, exported from Keychain Access as a `.p12` file and encoded with `base64 -i certificate.p12` |
| `MACOS_CERTIFICATE_PASSWORD` | The password chosen for that export |
| `NOTARY_KEY` | The full text of the App Store Connect API key, `AuthKey_<key id>.p8` |
| `NOTARY_KEY_ID` | The key ID in that file name |
| `NOTARY_ISSUER` | The issuer ID shown above the keys in App Store Connect |

Never commit any of these. Pull requests from forks cannot read them.

## On your own Mac

```sh
CODESIGN_IDENTITY="Developer ID Application" \
NOTARY_KEY=~/path/to/AuthKey_XXXXXXXXXX.p8 \
NOTARY_ISSUER=xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx \
scripts/package-macos
```

Without `NOTARY_KEY` the image is signed but not notarized. Without `CODESIGN_IDENTITY` it is signed for your own Mac only, and other Macs refuse to open it.
