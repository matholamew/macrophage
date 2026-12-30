#!/bin/sh
# Makes the two secrets that releases need and gives them to GitHub. For the owner of the repository,
# once, on a Mac. Running it again uses the same ones and only gives them to GitHub again.
#
#   UPDATE_KEY        signs the list of each release. Installed copies accept no other.
#   MAC_CERTIFICATE   signs the Mac app, so that macOS sees every version as the same app and does not
#                     ask for the screenshots folder again. It is not from Apple: a copy downloaded
#                     in a browser still needs "Open Anyway" the first time.
#
# The backup stays in ~/Library/Application Support/Macrophage keys. Without it, and without the
# secrets on GitHub, installed copies can never be updated again.
set -eu
keep="$HOME/Library/Application Support/Macrophage keys"
repo=matholamew/macrophage
umask 077
mkdir -p "$keep"
if [ ! -s "$keep/update-key" ]; then
    work=$(mktemp -d)
    trap 'rm -rf "$work"' EXIT
    ssh-keygen -q -t ed25519 -N "" -C macrophage -f "$work/k"
    # The file ends with 32 secret bytes and the 32 public ones that belong to them.
    sed '/^-----/d' "$work/k" | openssl base64 -d | perl -0777 -ne '/\x00\x00\x00\x40(.{32})(.{32})\x00\x00\x00/s or die "unexpected key file"; print unpack("H*", $1), " ", unpack("H*", $2)' > "$work/pair"
    cut -d' ' -f1 "$work/pair" | tr -d '\n' > "$keep/update-key"
    cut -d' ' -f2 "$work/pair" | tr -d '\n' > "$keep/update-key.public"
fi
if [ ! -s "$keep/certificate.p12" ]; then
    printf '[req]\ndistinguished_name=n\nx509_extensions=x\nprompt=no\n[n]\nCN=Macrophage\n[x]\nbasicConstraints=critical,CA:false\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=critical,codeSigning\n' > "$keep/certificate.conf"
    openssl req -x509 -newkey rsa:2048 -nodes -sha256 -days 9000 -config "$keep/certificate.conf" -keyout "$keep/certificate.key" -out "$keep/certificate.pem" 2>/dev/null
    openssl pkcs12 -export -inkey "$keep/certificate.key" -in "$keep/certificate.pem" -name Macrophage -passout pass:macrophage -out "$keep/certificate.p12"
    rm "$keep/certificate.key" "$keep/certificate.conf"
fi
if [ "${1:-}" != --local ]; then
    command -v gh >/dev/null || { echo "This needs GitHub's gh, signed in: https://cli.github.com" >&2; exit 1; }
    openssl base64 -in "$keep/certificate.p12" > "$keep/certificate.txt"
    # In a public repository the secrets are only for the job named "release", which only runs for main.
    if printf '{"deployment_branch_policy":{"protected_branches":false,"custom_branch_policies":true}}' | gh api -X PUT "repos/$repo/environments/release" --input - >/dev/null 2>&1; then
        gh api "repos/$repo/environments/release/deployment-branch-policies" --jq '.branch_policies[].name' | grep -qx main ||
            gh api -X POST "repos/$repo/environments/release/deployment-branch-policies" -f name=main >/dev/null
        gh secret set UPDATE_KEY --repo "$repo" --env release < "$keep/update-key"
        gh secret set MAC_CERTIFICATE --repo "$repo" --env release < "$keep/certificate.txt"
        for old in UPDATE_KEY MAC_CERTIFICATE; do gh secret delete "$old" --repo "$repo" 2>/dev/null || true; done
        echo "GitHub has the secrets. Only the release job can read them."
    else
        gh secret set UPDATE_KEY --repo "$repo" < "$keep/update-key"
        gh secret set MAC_CERTIFICATE --repo "$repo" < "$keep/certificate.txt"
        echo "GitHub has the secrets, but every workflow in the repository can read them: a free account cannot"
        echo "limit that while the repository is private. Run this again once it is public."
    fi
    rm "$keep/certificate.txt"
fi
echo "The public key, for KEY in update.blood:"
cat "$keep/update-key.public"; echo
