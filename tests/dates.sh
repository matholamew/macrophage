#!/bin/bash
# Whether a Mac shows the date that a result keeps, and no place. It has to for a JPG; the others are only told.
#   tests/dates.sh build/Macrophage.app/Contents/MacOS/macrophage
set -u
t=$(mktemp -d); mkdir "$t/data"; bad=0
trap 'rm -rf "$t"' EXIT
sed -n 's/^priv const DATED: str = "\(.*\)"$/\1/p' "$(dirname "$0")/../photo_tests.blood" | xxd -r -p > "$t/dated.jpg"
for form in jpg png webp; do
    printf '0\n%s 0 100 90 0\n' $form > "$t/data/settings.txt"
    said=$("$1" --data "$t/data" --convert "$t/dated.jpg" 2>&1 | tail -1); file=${said%%: *}
    all=$(mdimport -t -d3 "$file" 2>&1)
    seen=$(echo "$all" | grep -E 'ContentCreationDate"? =|ItemLatitude|AcquisitionModel')
    echo "$form: $(echo "$seen" | tr -s ' \n' ' ')"
    case $form-$seen in jpg-*2024-07-0*) ;; jpg-*) bad=1; echo "FAIL  the date does not show: $said"; echo "$all" | head -80; sips -g all "$file" ;; esac
    case $seen in *Latitude*|*Model*) bad=1; echo "FAIL  the place or the camera shows" ;; esac
    rm -f "$file"
done
exit $bad
