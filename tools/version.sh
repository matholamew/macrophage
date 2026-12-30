#!/bin/sh
# Prints the version, and fails when the places that name it differ.
set -eu
cd "$(dirname "$0")/.."
package=$(sed -n 's/^ *version: "\(.*\)".*/\1/p' package.blood | head -1)
inside=$(sed -n 's/^pub const VERSION: str = "\(.*\)"$/\1/p' update.blood)
plist=$(sed -n '/CFBundleShortVersionString/s/.*<string>\(.*\)<\/string>.*/\1/p' mac/Info.plist)
if [ -z "$package" ] || [ "$package" != "$inside" ] || [ "$package" != "$plist" ]; then
    echo "package.blood says $package, update.blood $inside, mac/Info.plist $plist. Make them the same." >&2
    exit 1
fi
echo "$package"
