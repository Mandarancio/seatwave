#!/bin/sh
# Build a standalone Pages directory with a curated set of repository media.
set -eu
cd "$(dirname "$0")/.."
dest=${1:-_site}
mkdir -p "$dest/media/features" "$dest/screenshots"
cp site/*.html site/*.css site/*.js site/*.svg site/*.woff2 site/Inter-LICENSE.txt "$dest/"
cp media/seatwave.mp4 "$dest/media/"
for clip in multi-seat pairing standard mosaic scroll canvas tabs overview panels grouping activities touchpad canvas-actions dialogs power-menu; do
    cp "media/features/$clip.mp4" "$dest/media/features/"
done
for image in seats canvas two-seats tiling mosaic scroll canvas-growth window-tabs overview panels grouping activity-preview touchpad canvas-group dialog-parent power-menu; do
    cp "screenshots/$image.png" "$dest/screenshots/"
done
python3 site/build-wiki.py "$dest"
