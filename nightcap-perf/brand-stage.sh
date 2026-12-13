#!/bin/bash
# Apply local Ayaz branding to the perf staging tree before Flatpak export.
set -eu
stage=${1:?}
app=io.github.CoderDayton.nightcap
share="$stage/files/share"
install -Dm644 nightcap-perf/art/aurora.png "$share/ayaz/aurora.png"
for helper in mocktail_settings mocktail_failure_dialog; do
 install -m755 "build-perf/out/$helper" "$stage/files/lib/mocktail/$helper"
 strip --strip-unneeded "$stage/files/lib/mocktail/$helper"
done
sed -i 's/^Name=Nightcap$/Name=Ayaz Player/;s/^Name=Settings$/Name=Ayaz Ayarları/' "$share/applications/$app.desktop"
for icon in "$share/icons/hicolor/"*x*/apps/"$app.png"; do
 size=$(basename "$(dirname "$(dirname "$icon")")")
 magick nightcap-perf/art/fox.png -resize "$size" "$icon"
done
rm -f "$share/icons/hicolor/scalable/apps/$app.svg" "$share/icons/hicolor/icon-theme.cache"
install -Dm644 -t "$share/doc/ayaz" LICENSE nightcap-perf/CHANGES
