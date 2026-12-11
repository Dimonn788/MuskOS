#!/usr/bin/env python3
"""Build the live desktop image as a delta over the base rootfs.

The live ISO needs the full 0.5.0 desktop (X11, GTK, openbox, the MuskOS
applications) but the base system is already shipped as muskos/rootfs.tar.gz
for the installer.  This script streams both tarballs once, keeps only the
entries that are new or differ (type, mode, symlink target, size, contents)
and writes the result atomically.

A plain tar cannot delete files from the base, so the script also writes
out/livedesk.remove: a manifest of base paths that do not exist in the live
root or that changed type (e.g. a base symlink that is a regular file in the
live image).  The initramfs removes those paths before applying the delta.

Usage:
    python build/make_livedesk.py [full.tar.gz] [delta.tar.gz]

Outputs:
    out/livedesk.delta.tar.gz
    out/livedesk.remove
"""
import hashlib
import io
import os
import sys
import tarfile

HERE = os.path.dirname(os.path.abspath(__file__))
WORK = os.path.dirname(HERE)
BASE = os.path.join(WORK, 'out', 'rootfs.tar.gz')
FULL = os.path.join(HERE, 'live', 'livedesk.tar.gz')
OUT = os.path.join(WORK, 'out', 'livedesk.delta.tar.gz')
REMOVE = os.path.join(WORK, 'out', 'livedesk.remove')
UI2 = os.path.join(HERE, 'ui2')
EXTRA_DIR = os.path.join(HERE, 'extra')
EXTRA_LINKS = os.path.join(HERE, 'extra.links')

# Applications whose libraries are intentionally left out of the live image
# (Firefox, mpv, mupdf are hundreds of megabytes).  Shipping their wrappers
# and menu entries would only produce broken icons, so they are dropped.
DROP = {
    'usr/bin/firefox', 'usr/bin/mpv', 'usr/bin/mupdf', 'usr/bin/mupdf-gl',
    'usr/share/applications/firefox.desktop',
    'usr/share/applications/mpv.desktop',
    'usr/share/applications/mupdf.desktop',
    'usr/share/applications/musk-browser.desktop',
}

# Packages whose libraries are not in the live image (see DROP and tmp/mktar.sh).
# Their entries are removed from the apk database, otherwise `apk add firefox`
# would think libvpx/ffmpeg are already installed and the browser would fail.
DROP_PKGS = {
    'firefox', 'mpv', 'mupdf', 'mupdf-gl', 'mupdf-libs',
    'libvpx', 'x265-libs', 'aom-libs', 'x264-libs', 'rav1e-libs', 'libjxl',
    'llvm22-libs', 'mesa', 'mesa-egl', 'mesa-gbm', 'mesa-gl', 'mesa-gles',
    'ffmpeg-libavcodec', 'ffmpeg-libavdevice', 'ffmpeg-libavfilter',
    'ffmpeg-libavformat', 'ffmpeg-libavutil', 'ffmpeg-libswresample',
    'ffmpeg-libswscale',
    'libheif-aom', 'libheif-ffmpeg', 'libheif-rav1e', 'libheif-x264',
    'libheif-x265',
}


def norm(name):
    while name.startswith('./'):
        name = name[2:]
    return name.rstrip('/')


def digest(data):
    return hashlib.md5(data).hexdigest()


def entry(m, data):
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
        return n, ('f', m.mode, len(data), digest(data))
    return n, ('o', m.mode, 0, '')


def load_overrides():
    """Files from build/ui2 are the source of truth for the MuskOS shell.

    The big livedesk.tar.gz snapshot was produced inside a VM and may still
    contain older binaries (or none of the newly added ones).  Treating ui2
    as an overlay makes the delta carry the freshly compiled musk-live,
    musk-installer, desktop, wallpapers and the updater, and prevents the
    removal manifest from deleting files that only exist in ui2.
    """
    out = {}
    if not os.path.isdir(UI2):
        return out
    # Windows/WSL does not preserve POSIX modes on NTFS; take the modes from
    # the same table patch_rootfs.py uses for the base image.
    modes = {}
    try:
        import patch_rootfs as pr
        for k, v in pr.ADD.items():
            modes[k[2:] if k.startswith('./') else k] = v
    except Exception:
        pass
    for root, dirs, files in os.walk(UI2):
        dirs.sort()
        for f in sorted(files):
            full = os.path.join(root, f)
            rel = os.path.relpath(full, UI2).replace(os.sep, '/')
            if rel in DROP or rel.startswith(('src/', 'src')):
                continue
            mode = modes.get(rel)
            if mode is None:
                mode = 0o755 if rel.startswith(('usr/bin/', 'usr/sbin/')) else 0o644
            try:
                if os.path.islink(full):
                    out[rel] = ('l', mode, os.readlink(full))
                else:
                    with open(full, 'rb') as fh:
                        out[rel] = ('f', mode, fh.read())
            except OSError:
                continue
    return out


# The live VM snapshot still carries its own /src tree and old version
# strings.  Neither belongs in the live desktop: the sources are build
# artefacts, and version files must come from the patched base rootfs.
EXCLUDE_PREFIXES = ('src/', 'src')
BASE_ONLY = {'etc/muskos/version', 'usr/sbin/musk-install',
             'usr/sbin/musk-boot', 'usr/bin/musk-open'}
try:
    import patch_rootfs as _pr
    BASE_ONLY |= {n[2:] if n.startswith('./') else n for n in _pr.VERSION_FILES}
    # Third-party binaries (Xray) live in the base rootfs only; the live image
    # must keep them from the base and must not ship a duplicate in the delta.
    BASE_ONLY |= {n[2:] if n.startswith('./') else n for n in _pr.EXTRA_SRC}
except Exception:
    BASE_ONLY |= {'etc/os-release', 'etc/motd', 'etc/issue', 'usr/bin/muskfetch'}


def make_entry(name, kind, mode, blob):
    ti = tarfile.TarInfo(name)
    ti.mode = mode
    if kind == 'f':
        ti.size = len(blob)
        return ti, blob
    ti.type = tarfile.SYMTYPE
    ti.linkname = blob
    return ti, None


def filter_db(data, drop):
    """Remove package blocks from the apk 'installed' database."""
    blocks = data.decode('utf-8', 'replace').split('\n\n')
    kept = []
    removed = []
    for b in blocks:
        if not b.strip():
            continue
        name = ''
        for line in b.splitlines():
            if line.startswith('P:'):
                name = line[2:]
                break
        if name in drop:
            removed.append(name)
        else:
            kept.append(b)
    return ('\n\n'.join(kept) + '\n').encode('utf-8'), removed


def stream(path):
    """Yield (TarInfo, data) sequentially; data is None for non-regular files."""
    with tarfile.open(path, 'r|gz') as tf:
        for m in tf:
            yield m, (tf.extractfile(m).read() if m.isreg() else None)


def main():
    full_path = sys.argv[1] if len(sys.argv) > 1 else FULL
    out_path = sys.argv[2] if len(sys.argv) > 2 else OUT
    if not os.path.isfile(BASE):
        raise SystemExit('make_livedesk: missing %s (run patch_rootfs.py first)' % BASE)
    if not os.path.isfile(full_path):
        raise SystemExit('make_livedesk: missing %s' % full_path)

    print('reading base %s ...' % BASE)
    base = {}
    for m, data in stream(BASE):
        e = entry(m, data)
        if e:
            base[e[0]] = e[1]

    tmp_path = out_path + '.tmp'
    full_names = set()
    full_names.update(n for n in BASE_ONLY if n in base)
    # The live image must keep the firmware shipped in the base rootfs (AMD
    # GPUs, added in 0.5.5); the old live snapshot simply does not have it.
    for n in base:
        if (n == 'lib/firmware' or n.startswith('lib/firmware/') or
                n == 'lib/modules' or n.startswith('lib/modules/')):
            full_names.add(n)
    actual_names = set()
    overrides = load_overrides()
    conflicts = []
    new_count = changed_count = kept = 0
    dropped = 0
    apk_removed = []
    print('comparing %s ...' % full_path)
    with tarfile.open(tmp_path, 'w:gz', compresslevel=9,
                      format=tarfile.GNU_FORMAT) as out:
        for m, data in stream(full_path):
            n = norm(m.name)
            actual_names.add(n)
            if n.startswith(EXCLUDE_PREFIXES):
                continue
            if n in BASE_ONLY:
                full_names.add(n)
                continue
            if n in overrides:
                kind, mode, blob = overrides[n]
                m, data = make_entry(n, kind, mode, blob)
            e = entry(m, data)
            if not e:
                continue
            n, cur = e
            if n in DROP:
                dropped += 1
                continue
            if n == 'lib/apk/db/installed' and data:
                data, removed_now = filter_db(data, DROP_PKGS)
                apk_removed.extend(removed_now)
            full_names.add(n)
            b = base.get(n)
            if b is None:
                keep = True
                new_count += 1
            elif b[0] != cur[0]:
                conflicts.append(n)
                keep = True
                changed_count += 1
            elif cur[0] == 'd':
                keep = b[1] != cur[1]
            elif cur[0] in ('l', 'h'):
                keep = b[1] != cur[1] or b[3] != cur[3]
            elif cur[0] == 'f':
                keep = b[1] != cur[1] or b[2] != cur[2] or b[3] != cur[3]
            else:
                keep = True
            if not keep:
                continue
            if b is not None and b[0] == cur[0]:
                changed_count += 1
            if data is not None and len(data) != m.size:
                import copy
                m = copy.copy(m)
                m.size = len(data)
            out.addfile(m, io.BytesIO(data) if data is not None else None)
            kept += 1

        # Files that exist in ui2 but not in the VM snapshot (new updater,
        # gold icons, ...).  Usually the patched base already has exactly the
        # same bytes; if not, ship them in the delta as well.
        for n in sorted(overrides):
            if n in full_names:
                continue
            kind, mode, blob = overrides[n]
            ti, data = make_entry(n, kind, mode, blob)
            e = entry(ti, data)
            if not e:
                continue
            _, cur = e
            full_names.add(n)
            b = base.get(n)
            if b == cur:
                continue
            out.addfile(ti, io.BytesIO(data) if data is not None else None)
            if b is None:
                new_count += 1
            else:
                changed_count += 1
            kept += 1

        # Extra files that are shipped only in the live image.  They are not
        # in the big installed-system tarball (e.g. libvpx, needed by firefox
        # from the Alpine repository), so they are added to the delta here.
        extra_added = 0
        if os.path.isdir(EXTRA_DIR):
            for root, dirs, files in os.walk(EXTRA_DIR):
                dirs.sort()
                files.sort()
                rel = os.path.relpath(root, EXTRA_DIR).replace(os.sep, '/')
                for f in files:
                    full = os.path.join(root, f)
                    name = f if rel == '.' else rel + '/' + f
                    if name in full_names:
                        continue
                    blob = open(full, 'rb').read()
                    ti = tarfile.TarInfo(name)
                    ti.size = len(blob)
                    ti.mode = 0o644
                    out.addfile(ti, io.BytesIO(blob))
                    full_names.add(name)
                    extra_added += 1
        if os.path.isfile(EXTRA_LINKS):
            for line in open(EXTRA_LINKS, encoding='utf-8'):
                line = line.strip()
                if not line or '->' not in line:
                    continue
                name, target = [x.strip() for x in line.split('->', 1)]
                if name in full_names:
                    continue
                ti = tarfile.TarInfo(name)
                ti.type = tarfile.SYMTYPE
                ti.linkname = target
                ti.mode = 0o777
                out.addfile(ti)
                full_names.add(name)
                extra_added += 1
    os.replace(tmp_path, out_path)

    removed = sorted(set([n for n in base if n not in full_names] + conflicts))
    tmp_rm = REMOVE + '.tmp'
    with open(tmp_rm, 'w', encoding='utf-8', newline='\n') as f:
        for n in removed:
            f.write(n + '\n')
    os.replace(tmp_rm, REMOVE)

    # verify: base + delta (after removals) reconstructs the full image
    print('verifying the delta ...')
    delta = {}
    for m, data in stream(out_path):
        e = entry(m, data)
        if e:
            delta[e[0]] = e[1]
    errors = 0
    checked = 0
    for m, data in stream(full_path):
        n = norm(m.name)
        if n.startswith(EXCLUDE_PREFIXES) or n in BASE_ONLY:
            continue
        if n in overrides:
            kind, mode, blob = overrides[n]
            m, data = make_entry(n, kind, mode, blob)
        e = entry(m, data)
        if not e:
            continue
        n, cur = e
        if n in DROP:
            continue
        if n == 'lib/apk/db/installed':
            continue
        got = delta.get(n) or base.get(n)
        checked += 1
        if got != cur:
            errors += 1
            if errors <= 10:
                print('  mismatch: %s' % n)

    for n in sorted(overrides):
        if n in actual_names:
            continue
        kind, mode, blob = overrides[n]
        ti, data = make_entry(n, kind, mode, blob)
        e = entry(ti, data)
        if not e:
            continue
        _, cur = e
        got = delta.get(n) or base.get(n)
        checked += 1
        if got != cur:
            errors += 1
            if errors <= 10:
                print('  mismatch: %s' % n)

    full_size = os.path.getsize(full_path)
    out_size = os.path.getsize(out_path)
    print('livedesk delta -> %s' % out_path)
    print('  base entries:   %d' % len(base))
    print('  full entries:   %d' % len(full_names))
    print('  delta entries:  %d (%d new, %d changed, %d type conflicts)' % (
        kept, new_count, changed_count, len(conflicts)))
    print('  removals:       %d (written to %s)' % (len(removed), REMOVE))
    print('  dropped apps:   %d (no libraries in the live image)' % dropped)
    print('  apk database:   %d packages marked as not installed' %
          len(set(apk_removed)))
    print('  extra files:    %d (live-only, e.g. libvpx)' % extra_added)
    print('  verification:   %s (%d entries)' % (
        'OK' if errors == 0 else 'FAILED, %d mismatches' % errors, checked))
    print('  full image:     %.1f MiB' % (full_size / 1048576.0))
    print('  delta image:    %.1f MiB (saved %.1f MiB, %.0f%%)' % (
        out_size / 1048576.0,
        (full_size - out_size) / 1048576.0,
        100.0 * (full_size - out_size) / full_size if full_size else 0.0))
    if errors:
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
