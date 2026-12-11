#!/usr/bin/env python3
"""Build an over-the-air MuskOS update and its manifest.

The older release is read straight from its ISO (the installed system is
"rootfs + live desktop delta - removals"), the new one from out/rootfs.tar.gz
and out/livedesk.delta.tar.gz.  Only changed/new files are packaged, so an
update is a few megabytes instead of the whole 240 MB ISO.

    python build/make_update.py
    python build/make_update.py --old-iso ../muskos-0.5.0/muskos-0.5.0.iso \
        --out out/updates

Output:
    out/updates/muskos-<version>-update.tar.gz
    out/updates/manifest.json
    out/updates/<channel>.json        (copy of manifest.json)

Publish the contents of out/updates on https://muskos.lovable.app/updates/.
"""
import argparse
import gzip
import hashlib
import json
import os
import shutil
import sys
import tarfile
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
WORK = os.path.dirname(HERE)
VERSION = open(os.path.join(HERE, 'VERSION'), encoding='utf-8').read().strip()

POST_INSTALL = r'''#!/bin/sh
# Desktop runtime for 0.5.6: Chromium (H.264/AAC), PipeWire (browser sound) and
# Mesa (AMD 3D / VA-API).  Runs synchronously so the user sees the progress and
# a reboot cannot interrupt a package database update.
command -v apk >/dev/null 2>&1 || exit 0
[ -x /usr/bin/musk-fix-modules ] && /usr/bin/musk-fix-modules
mkdir -p /var/log /var/lib/muskos 2>/dev/null
echo "Установка браузера, звука и 3D-драйверов (может занять несколько минут)…"
apk update || echo "нет доступа к репозиторию Alpine — проверьте интернет"
apk fix || echo "apk fix: часть файлов не удалось восстановить"
for p in pipewire pipewire-pulse wireplumber dbus tzdata \
         mesa mesa-dri-gallium mesa-egl mesa-gbm mesa-gl mesa-gles \
         mesa-va-gallium libva libva-utils mesa-utils chromium \
         avahi-libs svt-av1 xf86-video-amdgpu linux-firmware-amdgpu; do
    echo "  → $p"
    apk add --no-progress "$p" || echo "  ! $p не установлен"
done
[ -f /usr/share/applications/chromium.desktop ] && \
    sed -i 's|^Exec=.*|Exec=musk-browser %U|' \
        /usr/share/applications/chromium.desktop 2>/dev/null
echo "Готово."
exit 0
'''

DEFAULT_NOTES = [
    'Новый клиент VPN: подписки, серверы VLESS/Reality и Trojan, тест пинга, режим TUN.',
    'Ещё 5 обоев: Midnight, Sand, Forest, Violet, Ice.',
    'Установщик: подтверждение мышью, исправлена инверсия мыши по вертикали, индикатор установки.',
    'Настройки применяют тему сразу, без закрытия и повторного открытия.',
    'Обновления по интернету: musk-update и приложение «Обновления MuskOS».',
    'Улучшена загрузка драйверов и определение внешних USB-дисков в установщике.',
]


def norm(name):
    n = name.replace('\\', '/')
    while n.startswith('./'):
        n = n[2:]
    n = n.lstrip('/')
    if n in ('', '.'):
        return ''
    return n.rstrip('/')


def meta_of(m):
    n = norm(m.name)
    if not n:
        return None
    if m.isdir():
        return n, ('d', m.mode, 0, '')
    if m.issym():
        return n, ('l', m.mode, 0, m.linkname)
    if m.islnk():
        return n, ('h', m.mode, 0, norm(m.linkname))
    if m.isreg():
        return n, ('f', m.mode)
    return n, ('o', m.mode, 0, '')


def digest_file(fp):
    h = hashlib.sha256()
    while True:
        b = fp.read(1024 * 1024)
        if not b:
            break
        h.update(b)
    return h.hexdigest()


def scan_effective(base_path, delta_path, remove_path):
    """path -> (kind, mode, size, digest/link), path -> source ('base'/'delta')."""
    meta, src = {}, {}
    removed = set()
    if remove_path and os.path.isfile(remove_path):
        for line in open(remove_path, encoding='utf-8'):
            n = norm(line.strip())
            if n:
                removed.add(n)

    skip = {'lib/apk/db/installed'}
    keep_prefix = ('lib/modules/', 'lib/firmware/')
    with tarfile.open(base_path, 'r:gz') as tf:
        for m in tf:
            n = norm(m.name)
            if not n or n in skip or n.startswith(('src/', 'src')):
                continue
            if n in removed and not n.startswith(keep_prefix):
                continue
            if m.isdir():
                meta[n] = ('d', m.mode, 0, '')
            elif m.issym():
                meta[n] = ('l', m.mode, 0, m.linkname)
            elif m.islnk():
                meta[n] = ('h', m.mode, 0, norm(m.linkname))
            elif m.isreg():
                fp = tf.extractfile(m)
                meta[n] = ('f', m.mode, m.size, digest_file(fp))
            else:
                meta[n] = ('o', m.mode, 0, '')
            src[n] = 'base'

    if delta_path and os.path.isfile(delta_path):
        with tarfile.open(delta_path, 'r:gz') as tf:
            for m in tf:
                n = norm(m.name)
                if not n or n in skip or n.startswith(('src/', 'src')):
                    continue
                if m.isdir():
                    meta[n] = ('d', m.mode, 0, '')
                elif m.issym():
                    meta[n] = ('l', m.mode, 0, m.linkname)
                elif m.islnk():
                    meta[n] = ('h', m.mode, 0, norm(m.linkname))
                elif m.isreg():
                    fp = tf.extractfile(m)
                    meta[n] = ('f', m.mode, m.size, digest_file(fp))
                else:
                    meta[n] = ('o', m.mode, 0, '')
                src[n] = 'delta'
    return meta, src, removed


def add_entry(tf, m, data):
    ti = tarfile.TarInfo('files/' + norm(m.name))
    ti.mode = m.mode
    ti.uid = ti.gid = 0
    ti.uname = ti.gname = 'root'
    ti.mtime = 1764200000
    if m.isreg():
        ti.size = len(data)
        tf.addfile(ti, __import__('io').BytesIO(data))
    elif m.issym():
        ti.type = tarfile.SYMTYPE
        ti.linkname = m.linkname
        ti.size = 0
        tf.addfile(ti)
    elif m.isdir():
        ti.type = tarfile.DIRTYPE
        tf.addfile(ti)
    elif m.islnk():
        ti.type = tarfile.LNKTYPE
        ti.linkname = 'files/' + norm(m.linkname)
        tf.addfile(ti)


def build_payload(new_base, new_delta, old_meta, new_meta, new_src,
                  out_tar, tmpdir):
    changed = sorted(n for n in new_meta if new_meta.get(n) != old_meta.get(n))
    removed = sorted(n for n in old_meta if n not in new_meta)
    files = [n for n in changed if new_meta[n][0] == 'f']
    backup_paths = [n for n in changed if new_meta[n][0] in ('f', 'l')]
    print('  changed/new: %d files, %d removed' % (len(files), len(removed)))

    wanted = set(changed)
    written = set()
    with tarfile.open(out_tar, 'w:gz', compresslevel=9,
                      format=tarfile.GNU_FORMAT) as tf:
        def emit(m, data):
            n = norm(m.name)
            if n not in wanted or n in written:
                return
            if n in removed_set:
                return
            add_entry(tf, m, data)
            written.add(n)

        removed_set = set(removed)
        # base first, delta last: delta wins on duplicate paths
        with tarfile.open(new_base, 'r:gz') as tf_in:
            for m in tf_in:
                n = norm(m.name)
                if n in wanted and new_src.get(n) == 'base':
                    emit(m, tf_in.extractfile(m).read() if m.isreg() else None)
        with tarfile.open(new_delta, 'r:gz') as tf_in:
            for m in tf_in:
                n = norm(m.name)
                if n in wanted and new_src.get(n) == 'delta':
                    emit(m, tf_in.extractfile(m).read() if m.isreg() else None)

        # metadata files required by musk-update
        def text(name, body):
            ti = tarfile.TarInfo(name)
            ti.mode = 0o644
            ti.uid = ti.gid = 0
            ti.uname = ti.gname = 'root'
            ti.mtime = 1764200000
            data = body.encode('utf-8')
            ti.size = len(data)
            tf.addfile(ti, __import__('io').BytesIO(data))

        text('update.version', VERSION + '\n')
        text('post-install.sh', POST_INSTALL)
        text('update.files', ''.join('files/%s\n' % n for n in backup_paths))
        text('remove.txt', ''.join('%s\n' % n for n in removed))
        missing = wanted - written
        if missing:
            print('  warning: %d paths were not found in the new image' % len(missing))
            for n in sorted(missing)[:10]:
                print('    ', n)
    return changed, removed, files


def iso_extract(iso_path, rr_path, out_path):
    import pycdlib
    iso = pycdlib.PyCdlib()
    iso.open(iso_path)
    try:
        with open(out_path, 'wb') as f:
            iso.get_file_from_iso_fp(f, rr_path=rr_path)
    finally:
        iso.close()


def make_iso_old(iso_path, tmpdir):
    rootfs = os.path.join(tmpdir, 'old-rootfs.tar.gz')
    delta = os.path.join(tmpdir, 'old-delta.tar.gz')
    remove = os.path.join(tmpdir, 'old-remove.txt')
    print('reading the previous release from %s ...' % iso_path)
    iso_extract(iso_path, '/muskos/rootfs.tar.gz', rootfs)
    iso_extract(iso_path, '/muskos/livedesk.delta.tar.gz', delta)
    try:
        iso_extract(iso_path, '/muskos/livedesk.remove', remove)
    except Exception:
        open(remove, 'w').close()
    return rootfs, delta, remove


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--old-iso', default=os.path.normpath(os.path.join(
        WORK, '..', 'muskos-0.5.0', 'muskos-0.5.0.iso')))
    ap.add_argument('--base', default=os.path.join(WORK, 'out', 'rootfs.tar.gz'))
    ap.add_argument('--delta', default=os.path.join(WORK, 'out', 'livedesk.delta.tar.gz'))
    ap.add_argument('--remove', default=os.path.join(WORK, 'out', 'livedesk.remove'))
    ap.add_argument('--out', default=os.path.join(WORK, 'out', 'updates'))
    ap.add_argument('--version', default=VERSION)
    ap.add_argument('--build', default='',
                    help='short build id, defaults to out/build-id')
    ap.add_argument('--channel', default='stable')
    ap.add_argument('--min-version', default='0.5.0')
    ap.add_argument('--notes', default='')
    ap.add_argument('--no-iso', action='store_true',
                    help='build a full update from an empty system (for testing)')
    args = ap.parse_args()

    for p in (args.base, args.delta, args.remove):
        if not os.path.isfile(p):
            raise SystemExit('make_update: missing %s' % p)
    os.makedirs(args.out, exist_ok=True)

    tmpdir = tempfile.mkdtemp(prefix='muskos-update-')
    try:
        if args.no_iso:
            old_base = os.path.join(tmpdir, 'empty.tar.gz')
            with tarfile.open(old_base, 'w:gz'):
                pass
            old_delta = old_base
            old_remove = os.path.join(tmpdir, 'empty.remove')
            open(old_remove, 'w').close()
        else:
            if not os.path.isfile(args.old_iso):
                raise SystemExit('make_update: missing old ISO %s' % args.old_iso)
            old_base, old_delta, old_remove = make_iso_old(args.old_iso, tmpdir)

        print('scanning the installed systems ...')
        old_meta, _, _ = scan_effective(old_base, old_delta, old_remove)
        new_meta, new_src, _ = scan_effective(args.base, args.delta, args.remove)
        print('  old: %d entries, new: %d entries' % (len(old_meta), len(new_meta)))

        tar_name = 'muskos-%s-update.tar.gz' % args.version
        tar_path = os.path.join(args.out, tar_name)
        build_payload(args.base, args.delta, old_meta, new_meta, new_src,
                      tar_path, tmpdir)

        sha = hashlib.sha256(open(tar_path, 'rb').read()).hexdigest().upper()
        size = os.path.getsize(tar_path)
        notes = [n.strip() for n in args.notes.split('|') if n.strip()] or DEFAULT_NOTES
        bid = args.build
        if not bid:
            bid_path = os.path.join(WORK, 'out', 'build-id')
            if os.path.isfile(bid_path):
                bid = open(bid_path, encoding='utf-8').read().strip().upper()
        manifest = {
            'version': args.version,
            'build': bid or args.version,
            'codename': 'Renew',
            'channel': args.channel,
            'released': time.strftime('%Y-%m-%d'),
            'min_version': args.min_version,
            'size': size,
            'sha256': sha,
            'url': '/updates/' + tar_name,
            'notes': notes,
        }
        mpath = os.path.join(args.out, 'manifest.json')
        with open(mpath, 'w', encoding='utf-8', newline='\n') as f:
            json.dump(manifest, f, ensure_ascii=False, indent=2)
            f.write('\n')
        shutil.copyfile(mpath, os.path.join(args.out, args.channel + '.json'))
        with open(os.path.join(args.out, 'SHA256SUMS'), 'w',
                  encoding='utf-8', newline='\n') as f:
            f.write('%s  %s\n' % (sha, tar_name))
        print('update  %s  %.1f MiB' % (tar_path, size / 1048576.0))
        print('sha256  %s' % sha)
        print('manifest %s' % mpath)
    finally:
        shutil.rmtree(tmpdir, ignore_errors=True)


if __name__ == '__main__':
    main()
