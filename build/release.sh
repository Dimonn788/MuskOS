#!/bin/sh
# Build the ISO, the over-the-air update and publish them to the site folder.
#   sh build/release.sh
# Requires the previous release ISO at ../muskos-0.5.0/muskos-0.5.0.iso for
# the update diff (override with MUSKOS_OLD_ISO=/path/to.iso).
set -e
cd "$(dirname "$0")/.."
V=$(cat build/VERSION)

echo "== building MuskOS $V"
sh build/build.sh

echo "== building the update bundle"
if [ -n "${MUSKOS_OLD_ISO:-}" ]; then
  python build/make_update.py --old-iso "$MUSKOS_OLD_ISO"
else
  python build/make_update.py
fi

mkdir -p site/public/updates
cp -f out/updates/manifest.json out/updates/stable.json \
      out/updates/muskos-"$V"-update.tar.gz site/public/updates/

# keep the download panel on the site in sync with the fresh ISO
ISO="out/muskos-$V.iso"
BID=$(cat out/build-id 2>/dev/null | tr -d ' \r\n')
[ -n "$BID" ] || BID=$(date +%H%M)
ISO_NAME="0.5.5.$BID.iso"
TAG=${MUSKOS_TAG:-v0.5.5renew}
ISO_HASH=$(sha256sum "$ISO" | awk '{ print toupper($1) }')
ISO_SIZE=$(wc -c <"$ISO" | tr -d ' ')
sed -i "s/isoSha256: '[0-9A-Fa-f]*'/isoSha256: '$ISO_HASH'/" site/src/config.ts
sed -i "s/isoSize: '[^']*'/isoSize: '$((ISO_SIZE / 1048576)) МБ'/" site/src/config.ts
sed -i "s#isoUrl: '[^']*'#isoUrl: 'https://github.com/Dimonn788/MuskOS/releases/download/$TAG/$ISO_NAME'#" \
    site/src/config.ts

if command -v npm >/dev/null 2>&1; then
  echo "== building the website"
  ( cd site && npm run build )
fi

RDIR="../muskos-$V"
mkdir -p "$RDIR"
cp -f "out/muskos-$V.iso" "$RDIR/$ISO_NAME"
echo
echo "release: $RDIR/$ISO_NAME"
ls -l "$RDIR/$ISO_NAME"
sha256sum "out/muskos-$V.iso" 2>/dev/null || true
echo "update:  out/updates/muskos-$V-update.tar.gz (also in site/public/updates)"
