#!/bin/sh
# Writes FOLDER/update.txt, the signed list that every installed copy of Macrophage reads.
#   tools/list-update.sh FOLDER VERSION < seed
# FOLDER holds the files of the release. The secret key comes in as 64 hex digits, so that it is never
# part of a command. With `update.blood` naming a public key, one that does not belong to it is refused.
# Needs OpenSSL 3.
set -eu
folder=$1 version=$2
here=$(cd "$(dirname "$0")/.." && pwd -P)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
umask 077
seed=$(tr -d ' \r\n')
printf '%s' "$seed" | grep -Eq '^[0-9a-f]{64}$' || { echo "The key is not 64 hex digits." >&2; exit 1; }
# The fixed start of every Ed25519 key file, and then the key itself.
printf '302e020100300506032b657004220420%s' "$seed" | perl -ne 'print pack("H*", $_)' > "$work/key.der"
hex() { od -An -v -tx1 | tr -d ' \n'; }
public=$(openssl pkey -inform DER -in "$work/key.der" -pubout -outform DER | tail -c 32 | hex)
known=${UPDATE_PUBLIC_KEY-$(sed -n 's/^pub const KEY: str = "\(.*\)"$/\1/p' "$here/update.blood")}
if [ "$public" != "$known" ]; then
    echo "The secret key belongs to the public key $public, but update.blood has \"$known\"." >&2
    exit 1
fi
sum() { if command -v sha256sum >/dev/null; then sha256sum "$1"; else shasum -a 256 "$1"; fi | cut -d' ' -f1; }
line() { printf '%s %s %s\n' "$1" "$(sum "$folder/$2")" "$2"; }
{
    echo "macrophage $version"
    line mac Macrophage-mac.zip
    line windows Macrophage-windows.zip
    line linux macrophage-linux.tar.gz
} > "$work/body"
openssl pkeyutl -sign -rawin -inkey "$work/key.der" -keyform DER -in "$work/body" -out "$work/signature"
{ hex < "$work/signature"; echo; cat "$work/body"; } > "$folder/update.txt"
