# DriveLink apt repository

GitHub Pages serves the signed apt repository beside the user guide. Clients install from it with the [published instructions](https://drivelinkorg.github.io/drivelink_v2/apt/).

## Layout

The `noble` and `resolute` suites each publish `main` for amd64 and arm64. Ubuntu-specific version suffixes let both suites share the package pool.
`noble-main` and `resolute-main` hold the newest build of the [Main channel](../channels/README.md#how-a-version-is-published), with the same set of packages
(distribution/D-45). They have a pool folder and a signing key of their own, so that neither channel can change the other's packages.

```text
dists/<suite>/{Release,InRelease,Release.gpg}
dists/<suite>/main/binary-{amd64,arm64}/Packages{,.gz}
pool/main/d/<package>/<package>_<version>_<arch>.deb           # the release suites
pool/main-channel/d/<package>/<package>_<version>_<arch>.deb   # the Main suites
```

| Input | Use |
|---|---|
| [Public key](drivelink-archive-keyring.asc) | Published with the repository, for clients to verify signatures |
| [Expected fingerprint](FINGERPRINT) | Pins the release signing key |
| `drivelink-main-archive-keyring.asc`, `FINGERPRINT-MAIN` | The same two for the Main suites |
| [Standalone index](index.html) | Landing page for an apt-only build. The combined site uses the guide's home page |
| [Key setup script](create_signing_key.sh) | Owner-only creation or rotation of the release key and its Actions secret |

The app itself sets a client's source, key and channel with each update ([on Ubuntu](../../host/update/README.md#on-ubuntu)). It has the public keys built in, so a
new key reaches those clients only with a version that has it.

Each suite holds its newest version only. The branch `gh-pages` has what is published. Older packages stay attached to their GitHub releases.

**ROS 2:** `noble` carries Jazzy and `resolute` Lyrical, five packages each, named `ros-<distro>-drivelink…`. The bringup package pins the matching DriveLink version of the hardware plugin, host library, hardware capabilities library and protocol library. [Installation](https://drivelinkorg.github.io/drivelink_v2/ros/install/)

## How it is built and published

| Stage | What runs |
|---|---|
| Build packages | [package_linux.py](../../tools/package_linux.py) and, with Bloom, [package_ros.py](../../tools/package_ros.py) |
| Build and verify indexes | [apt_repo.py](../../tools/apt_repo.py): `build` creates and signs the tree; `verify` uses apt to check trust, index integrity and resolution, and that altered or incorrectly signed inputs are refused |
| Test signing and installation | CI's `apt-repo` job, with a disposable key, then `apt-install` in clean ROS containers ([jobs](../../docs/development.md#jobs)). Locally, the [`apt-repo` check](../../docs/development.md#deb-and-apt-repo) |
| Publish a release tag | `apt-publish` signs with the release key |
| Publish a Main build | `main-channel.yml` signs with Main's key |
| Write the website | [`pages.yml`](../../docs/development.md#main-channelyml-withdrawyml-and-pagesyml) replaces the part of the caller, verifies every suite with the committed public keys, updates `gh-pages` and deploys |

- **Published trees are dated when they are signed,** not with the commit's time: apt keeps the list it has when a new one is older, and a
  withdrawal publishes older packages again.

## The signing keys

- **Main's key** comes from [create_keys.sh](../channels/README.md#the-keys), which also says how to replace it. The rest of this section is about the release key.
- Routine checks use disposable keys. The repository owner manages the sign-only Ed25519 release key and keeps an encrypted offline backup.
- The `apt-repo` Actions environment holds `APT_SIGNING_KEY`, and the index key beside it, and admits only `v*` tags. Only the signing steps receive them.

**Create or rotate it** from the repository root, with `gh` authenticated as the owner and a backup path outside the repository:

```sh
sh packaging/apt/create_signing_key.sh /path/to/encrypted-backup
```

- Commit the public key and fingerprint together.
- After a rotation, existing clients must fetch the updated public key ([client key setup](https://drivelinkorg.github.io/drivelink_v2/apt/#add-the-repository)).
- **Before the five-year expiration,** extend the key from the offline backup with `gpg --quick-set-expire <fingerprint> 5y`, export the updated public key, and replace the signing secret.

**First deployment:** set **Settings → Pages → Source** to **GitHub Actions**, and allow both `main` and `v*` tags (`pages.yml` runs for both) in the `github-pages` environment's deployment rules.
