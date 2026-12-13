#!/bin/sh
# Installs the Ayaz launcher for the current user from an unpacked release.
# Usage: ./install.sh            install into ~/.local
#        ./install.sh --remove   remove the launcher (the Flatpak stays)
set -eu
here=$(cd "$(dirname "$0")" && pwd)
prefix=${AYAZ_PREFIX:-$HOME/.local}
if [ "${1:-}" = "--remove" ]; then
  rm -f "$prefix/bin/nightcap-perf" "$prefix/bin/ayaz" \
    "$prefix/share/applications/ayaz.desktop" \
    "$prefix/share/icons/hicolor/512x512/apps/ayaz.png"
  rm -rf "$prefix/share/ayaz"
  echo "Ayaz başlatıcısı kaldırıldı. Flatpak paketi için: flatpak uninstall --user io.github.Orvii.Ayaz"
  exit 0
fi
(cd "$here/share/ayaz" && sha256sum -c SHA256SUMS)
install -Dm755 "$here/bin/nightcap-perf" "$prefix/bin/nightcap-perf"
ln -sf nightcap-perf "$prefix/bin/ayaz"
mkdir -p "$prefix/share/ayaz"
cp -f "$here/share/ayaz/"* "$prefix/share/ayaz/"
install -Dm644 "$here/share/applications/ayaz.desktop" "$prefix/share/applications/ayaz.desktop"
install -Dm644 "$here/share/icons/hicolor/512x512/apps/ayaz.png" \
  "$prefix/share/icons/hicolor/512x512/apps/ayaz.png"
command -v update-desktop-database >/dev/null 2>&1 &&
  update-desktop-database -q "$prefix/share/applications" || true
echo "Ayaz başlatıcısı kuruldu: $prefix/bin/ayaz"
echo "İlk açılışta 'Hesap ve kurulum' sekmesinden Ayaz Player'ı kur."
