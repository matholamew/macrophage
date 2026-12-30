#!/bin/sh
# Moves Macrophage to another version of Blood: the pin, the lock file, the build scripts and any
# renames that Blood knows how to make by itself. Then runs the tests. Commits nothing.
#   ./upgrade-blood.sh           to the newest release
#   ./upgrade-blood.sh --check   only say whether there is a newer one: 0 yes, 1 no
#   ./upgrade-blood.sh 0.0.29    to this one
set -eu
cd "$(dirname "$0")"
old=$(sed -n 's/^ *toolchain: "\(.*\)".*/\1/p' package.blood)
new=${1:-}
case $new in ''|--check)
    new=$(git ls-remote --tags --refs https://github.com/anomalyco/blood.git 'v*' | sed -n 's|.*refs/tags/v\([0-9]*\.[0-9]*\.[0-9]*\)$|\1|p' | sort -t. -k1,1n -k2,2n -k3,3n | tail -1)
    [ -n "$new" ] || { echo "Could not ask GitHub for Blood's releases." >&2; exit 2; } ;;
esac
if [ "$old" = "$new" ]; then echo "Already on Blood $old."; [ "${1:-}" != --check ] || exit 1; exit 0; fi
echo "Blood $old -> $new"
[ "${1:-}" != --check ] || exit 0
[ -z "$(git status --porcelain)" ] || { echo "Commit or put away your changes first." >&2; exit 2; }

root="${BLOOD_HOME:-$HOME/.blood}"
if [ ! -x "$root/toolchains/v$new/blood" ]; then
    script=$(mktemp)
    curl -fsSL "https://raw.githubusercontent.com/anomalyco/blood/v$new/tools/install/install.sh" -o "$script"
    sh "$script" --version "$new" --root "$root"
    rm -f "$script"
fi
export PATH="$root/bin:$PATH" BLOOD_CACHE_DIR="${BLOOD_CACHE_DIR:-$HOME/.cache/macrophage-build}"
# The new compiler has to do this work, not the one that package.blood still names.
BLOOD_TOOLCHAIN="$new" blood pkg update
BLOOD_TOOLCHAIN="$new" blood rewrite --from "$old" --to "$new" --apply --allow-dirty
# Everywhere else the version is written down.
o=$(echo "$old" | sed 's/\./\\./g')
for f in package.blood build.sh build-linux.sh build-windows.ps1 README.md .github/workflows/build.yml; do
    sed "s/\([^0-9.]\)$o\([^0-9]\)/\1$new\2/g; s/\([^0-9.]\)$o\$/\1$new/" "$f" > "$f.new"
    cat "$f.new" > "$f"; rm "$f.new"
done
echo "Notes on what changed: $root/toolchains/v$new/share/migrations/UPGRADE.md"
blood test .
git --no-pager diff --stat
