#!/bin/sh
# Populate a new GitHub wiki once. Later edits belong to the wiki's own history.
set -eu
dest=${1:?Pass a fresh checkout of the wiki}
if [ -n "$(git -C "$dest" status --porcelain)" ]; then
    echo "The wiki checkout has pending edits." >&2
    exit 1
fi
if git -C "$dest" rev-parse --verify HEAD >/dev/null 2>&1; then
    if [ "$(git -C "$dest" ls-files)" != Home.md ] ||
       [ "$(git -C "$dest" rev-list --count HEAD)" != 1 ] ||
       ! grep -Eq '^#? *Seatwave *$' "$dest/Home.md" ||
       [ "$(grep -c '[^[:space:]]' "$dest/Home.md")" != 1 ]; then
        echo "Preserving the existing wiki."
        exit 0
    fi
fi
for source in docs/wiki/*.md; do
    # GitHub renders page links without file extensions in the Wiki tab.
    sed -E 's@\]\(([A-Za-z-]+)\.md\)@](https://github.com/Mandarancio/seatwave/wiki/\1)@g' "$source" > "$dest/${source##*/}"
done
git -C "$dest" add -- '*.md'
git -C "$dest" commit -m 'wiki: publish the Seatwave handbook'
git -C "$dest" push origin HEAD
