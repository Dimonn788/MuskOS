#!/bin/sh
# Build MuskOS from source in one command:
#   sh build/build.sh
# Every step is logged to out/build.log; the build stops on the first error.
set -e
cd "$(dirname "$0")/.."
PY=${PYTHON:-python}
LOG=out/build.log
mkdir -p out
: > "$LOG"

run() {
  echo "== $*" >>"$LOG"
  echo "== $*"
  if ! "$@" >>"$LOG" 2>&1; then
    echo "FAILED: $*" >&2
    tail -n 60 "$LOG" >&2
    exit 1
  fi
}

run "$PY" build/patch_rootfs.py
run "$PY" build/make_livedesk.py
run "$PY" build/patch_initramfs.py
run "$PY" build/patch_bootimg.py
run "$PY" build/patch_efi.py
run "$PY" build/build_iso.py
run "$PY" build/test_static.py

V=$(cat build/VERSION)
for f in out/rootfs.tar.gz out/livedesk.delta.tar.gz out/initramfs.gz \
         out/boot.img.gz out/efiboot.img "out/muskos-$V.iso"; do
  [ -s "$f" ] || { echo "missing build output: $f" >&2; exit 1; }
done
if [ "out/muskos-$V.iso" -ot out/rootfs.tar.gz ]; then
  echo "ISO is older than the rootfs - build did not refresh it" >&2
  exit 1
fi

echo "build OK"
tail -n 25 "$LOG"
