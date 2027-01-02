#!/bin/sh
# Usage: download.sh SHA256 FILE URL...
# Save FILE from the first URL that returns the expected bytes. Try all URLs three times.
set -eu
digest=$1 file=$2
shift 2

for attempt in 1 2 3; do
    for url; do
        if timeout 120 wget -q -T 20 -O "$file" "$url" &&
            printf '%s  %s\n' "$digest" "$file" | sha256sum -c - >/dev/null 2>&1; then
            exit 0
        fi
        echo "Attempt $attempt did not get the expected file from $url" >&2
    done
    [ "$attempt" -eq 3 ] || sleep "$((attempt * 10))"
done
rm -f "$file"
exit 1
