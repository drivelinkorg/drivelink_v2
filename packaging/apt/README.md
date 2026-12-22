# DriveLink apt repository

GitHub Pages serves the signed apt repository beside the user guide. Clients install from it with the [published instructions](https://drivelinkorg.github.io/drivelink_v2/apt/).

## Layout

The `noble` and `resolute` suites each publish `main` for amd64 and arm64. Ubuntu-specific version suffixes let both suites share the package pool.

```text
dists/<suite>/{Release,InRelease,Release.gpg}
dists/<suite>/main/binary-{amd64,arm64}/Packages{,.gz}
pool/main/d/<package>/<package>_<version>_<arch>.deb
```

| Input | Use |
|---|---|
| [Public key](drivelink-archive-keyring.asc) | Published with the repository, for clients to verify signatures |
| [Expected fingerprint](FINGERPRINT) | Pins the release signing key |
| [Standalone index](index.html) | Landing page for an apt-only build. The combined site uses the guide's home page |
| [Key setup script](create_signing_key.sh) | Owner-only creation or rotation of the release key and its Actions secret |

The latest verified release tree is mirrored to `gh-pages`. Older packages stay attached to their GitHub releases.

**ROS 2:** `noble` carries Jazzy and `resolute` Lyrical, five packages each, named `ros-<distro>-drivelink…`. The bringup package pins the matching DriveLink version of the hardware plugin, host library, hardware capabilities library and protocol library. [Installation](https://drivelinkorg.github.io/drivelink_v2/ros/install/)

## How it is built and published

| Stage | What runs |
|---|---|
| Build packages | [package_linux.py](../../tools/package_linux.py) and, with Bloom, [package_ros.py](../../tools/package_ros.py) |
| Build and verify indexes | [apt_repo.py](../../tools/apt_repo.py): `build` creates and signs the tree; `verify` uses apt to check trust, index integrity and resolution, and that altered or incorrectly signed inputs are refused |
| Test signing and installation | CI's `apt-repo` job, with a disposable key, then `apt-install` in clean ROS containers ([jobs](../../docs/development.md#jobs)). Locally, the [`apt-repo` check](../../docs/development.md#deb-and-apt-repo) |
| Publish a release tag | `apt-publish` signs with the release key, verifies the combined guide and apt tree and mirrors it to `gh-pages`; `guide-deploy` deploys the same artifact to Pages |
| Publish docs on `main` | [`docs.yml`](../../docs/development.md#docsyml) overlays the rebuilt guide onto the signed tree from `gh-pages`, which it verifies and leaves untouched |

## The signing key

- Routine checks use disposable keys. The repository owner manages the sign-only Ed25519 release key and keeps an encrypted offline backup.
- The `apt-repo` Actions environment holds `APT_SIGNING_KEY` and admits only `v*` tags. Only the signing step receives that secret.

**Create or rotate it** from the repository root, with `gh` authenticated as the owner and a backup path outside the repository:

```sh
sh packaging/apt/create_signing_key.sh /path/to/encrypted-backup
```

- Commit the public key and fingerprint together.
- After a rotation, existing clients must fetch the updated public key ([client key setup](https://drivelinkorg.github.io/drivelink_v2/apt/#add-the-repository)).
- **Before the five-year expiration,** extend the key from the offline backup with `gpg --quick-set-expire <fingerprint> 5y`, export the updated public key, and replace the signing secret.

**First deployment:** set **Settings → Pages → Source** to **GitHub Actions**, and allow both `main` (for `docs.yml`) and `v*` tags (for `ci.yml`'s `guide-deploy`) in the `github-pages` environment's deployment rules.
