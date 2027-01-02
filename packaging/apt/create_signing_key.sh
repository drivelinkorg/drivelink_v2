#!/bin/sh
# Create the signing key of the release's apt suites (H3d), or with `main` a new one for the Main channel's.
# Run by the repository owner from the repository root (Git Bash on Windows, or Linux/WSL), with
# gpg and an authenticated gh:
#
#     sh packaging/apt/create_signing_key.sh <backup file outside the repository> [main]
#
# It makes a sign-only ed25519 key in a temporary GNUPGHOME and:
#   1. creates the GitHub Environment `apt-repo`, deployable only from `v*`
#      tags (for Main `main-channel`, only from the branch main), and stores the
#      armored secret key in it as APT_SIGNING_KEY;
#   2. writes an offline backup of the secret key, encrypted with a
#      passphrase gpg asks for;
#   3. writes the public key and its fingerprint into packaging/apt/;
#   4. deletes the temporary GNUPGHOME.
# The secret key goes only to the pipe into `gh secret set` and to the
# encrypted backup: it is never printed or written in the clear.
# Rotation: run it again (the secret is replaced), commit the new public key
# and FINGERPRINT, and tell users to fetch the new key (docs/pi-setup.md).
# Main's first key comes from packaging/channels/create_keys.sh.
set -eu

backup=${1:?usage: sh packaging/apt/create_signing_key.sh <backup file outside the repository> [main]}
repo=${DRIVELINK_REPO:-drivelinkorg/drivelink_v2}
here=packaging/apt
case ${2:-release} in
release) environment=apt-repo rule='v*' type=tag name=repository public=drivelink-archive-keyring.asc fingerprint=FINGERPRINT ;;
main) environment=main-channel rule=main type=branch name='Main channel' public=drivelink-main-archive-keyring.asc
    fingerprint=FINGERPRINT-MAIN ;;
*) echo "the second argument is main or nothing" >&2; exit 2 ;;
esac
[ -f "$here/create_signing_key.sh" ] || { echo "run from the repository root" >&2; exit 2; }
[ ! -e "$backup" ] || { echo "$backup exists; choose a new file" >&2; exit 2; }
if ! command -v gpg >/dev/null || ! command -v gh >/dev/null; then
    echo "needs gpg and gh" >&2
    exit 2
fi

GNUPGHOME=$(mktemp -d)
export GNUPGHOME
chmod 700 "$GNUPGHOME"
trap 'gpgconf --kill all >/dev/null 2>&1 || true; rm -rf "$GNUPGHOME"' EXIT

gpg --batch --pinentry-mode loopback --passphrase '' \
    --quick-gen-key "DriveLink apt $name signing key" ed25519 sign 5y
fpr=$(gpg --list-secret-keys --with-colons | awk -F: '/^fpr:/ { print $10; exit }')
[ ${#fpr} -eq 40 ] || { echo "no fingerprint found" >&2; exit 1; }
echo "fingerprint: $fpr"

echo "creating the environment $environment ($type $rule only)"
printf '{"deployment_branch_policy":{"protected_branches":false,"custom_branch_policies":true}}' |
    gh api -X PUT "repos/$repo/environments/$environment" --input - >/dev/null
gh api "repos/$repo/environments/$environment/deployment-branch-policies" --jq '.branch_policies[].name' |
    grep -Fqx "$rule" ||
    gh api -X POST "repos/$repo/environments/$environment/deployment-branch-policies" \
        -f name="$rule" -f type="$type" >/dev/null
gpg --armor --export-secret-keys "$fpr" | gh secret set APT_SIGNING_KEY --env "$environment" --repo "$repo"

echo "writing the encrypted backup (gpg asks for its passphrase)"
gpg --armor --export-secret-keys "$fpr" |
    gpg --pinentry-mode loopback --symmetric --armor --output "$backup"

gpg --armor --export "$fpr" > "$here/$public"
echo "$fpr" > "$here/$fingerprint"
echo "done: $here/$public and $here/$fingerprint written;"
echo "the secret is in the $environment environment; keep $backup offline"
