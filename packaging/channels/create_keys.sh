#!/bin/sh
# Create the keys that sign the channel indexes and the Main channel's apt suites. Run by the repository
# owner, once, from the repository root (Git Bash on Windows, or Linux/WSL), with openssl, gpg and an
# authenticated gh:
#
#     sh packaging/channels/create_keys.sh <backup file outside the repository>
#
# It makes a current and a spare Ed25519 index key for each channel, and a sign-only apt key. Then it
#   1. writes an offline backup of all five secret keys, encrypted with a passphrase that gpg asks for, and
#      opens it again to check it;
#   2. stores the current keys in GitHub: Release's in the environment `apt-repo`, which only `v*` tags can use,
#      and Main's two in the environment `main-channel`, which only the branch `main` can use;
#   3. writes the public keys into packaging/channels/keys.json and packaging/apt/.
# The spare keys are only in the backup. A secret key goes only through pipes, into `gh secret set` and
# into the encrypted backup: it is never printed, passed as an argument or written in the clear.
# What to do when a key is lost or stolen: packaging/channels/README.md.
set -eu

backup=${1:?usage: sh packaging/channels/create_keys.sh <backup file outside the repository>}
repo=${DRIVELINK_REPO:-drivelinkorg/drivelink_v2}
keys=packaging/channels/keys.json
apt=packaging/apt
[ -f "$keys" ] || { echo "run from the repository root" >&2; exit 2; }
[ ! -e "$backup" ] || { echo "$backup exists; choose a new file" >&2; exit 2; }
if grep -Eq '[0-9a-f]{64}' "$keys"; then
    echo "$keys already holds keys. Replacing one: packaging/channels/README.md" >&2
    exit 2
fi
for program in openssl gpg gh; do
    command -v "$program" >/dev/null || { echo "needs $program" >&2; exit 2; }
done

# The name and type of every branch or tag rule of an environment, one per line.
rules() {
    gh api "repos/$repo/environments/$1/deployment-branch-policies" --jq '.branch_policies[] | .type + " " + .name'
}

[ "$(rules apt-repo)" = 'tag v*' ] || { echo "the environment apt-repo must admit v* tags only" >&2; exit 1; }

GNUPGHOME=$(mktemp -d)
export GNUPGHOME
chmod 700 "$GNUPGHOME"
trap 'gpgconf --kill all >/dev/null 2>&1 || true; rm -rf "$GNUPGHOME"' EXIT

# The public key of the secret key on stdin, as 64 hex digits.
public() {
    openssl pkey -pubout -outform DER | tail -c 32 | od -An -v -tx1 | tr -d ' \n'
}

release=$(openssl genpkey -algorithm ed25519)
release_spare=$(openssl genpkey -algorithm ed25519)
main=$(openssl genpkey -algorithm ed25519)
main_spare=$(openssl genpkey -algorithm ed25519)
gpg --batch --quiet --pinentry-mode loopback --passphrase '' \
    --quick-gen-key 'DriveLink Main channel apt signing key' ed25519 sign 5y
fpr=$(gpg --list-secret-keys --with-colons | awk -F: '/^fpr:/ { print $10; exit }')
[ ${#fpr} -eq 40 ] || { echo "no fingerprint found" >&2; exit 1; }

everything() {
    printf 'DriveLink signing keys\n'
    printf '\nIndex of Release, current:\n%s\n\nIndex of Release, spare:\n%s\n' "$release" "$release_spare"
    printf '\nIndex of Main, current:\n%s\n\nIndex of Main, spare:\n%s\n' "$main" "$main_spare"
    printf '\napt suites of Main:\n'
    gpg --batch --armor --export-secret-keys "$fpr"
}

echo "writing the encrypted backup (gpg asks for a new passphrase)"
everything | gpg --pinentry-mode loopback --symmetric --armor --output "$backup"
echo "checking the backup (gpg asks for the passphrase again)"
sum=$(everything | openssl dgst -sha256)
[ "$(gpg --quiet --pinentry-mode loopback --decrypt "$backup" | openssl dgst -sha256)" = "$sum" ] || {
    echo "the backup doesn't open or isn't complete. Nothing was stored; delete $backup and start again" >&2
    exit 1
}

echo "creating the environment main-channel (the branch main only)"
printf '{"deployment_branch_policy":{"protected_branches":false,"custom_branch_policies":true}}' |
    gh api -X PUT "repos/$repo/environments/main-channel" --input - >/dev/null
[ -n "$(rules main-channel)" ] ||
    gh api -X POST "repos/$repo/environments/main-channel/deployment-branch-policies" \
        -f name=main -f type=branch >/dev/null
[ "$(rules main-channel)" = 'branch main' ] || { echo "main-channel must admit the branch main only" >&2; exit 1; }

printf '%s\n' "$release" | gh secret set INDEX_SIGNING_KEY --env apt-repo --repo "$repo"
printf '%s\n' "$main" | gh secret set INDEX_SIGNING_KEY --env main-channel --repo "$repo"
gpg --batch --armor --export-secret-keys "$fpr" | gh secret set APT_SIGNING_KEY --env main-channel --repo "$repo"

cat > "$keys" <<JSON
{
  "release": {
    "current": "$(printf '%s\n' "$release" | public)",
    "spare": "$(printf '%s\n' "$release_spare" | public)"
  },
  "main": {
    "current": "$(printf '%s\n' "$main" | public)",
    "spare": "$(printf '%s\n' "$main_spare" | public)"
  }
}
JSON
gpg --armor --export "$fpr" > "$apt/drivelink-main-archive-keyring.asc"
echo "$fpr" > "$apt/FINGERPRINT-MAIN"
echo "done: commit $keys, $apt/drivelink-main-archive-keyring.asc and $apt/FINGERPRINT-MAIN,"
echo "and keep $backup offline"
