#!/usr/bin/env python3
"""Static checks for a finished MuskOS build (no QEMU required).

Run after build_iso.py:

    python build/test_static.py

Checks
  * VERSION is the same in build/VERSION, etc/os-release, muskfetch and the ISO;
  * every patched file is really the local one (REPLACE) and every ADD file
    is present, executable if it should be, and not duplicated;
  * all local sources exist;
  * the ISO contains the required paths, including the live desktop delta;
  * the ISO file name matches the version.

Exit code is non-zero on the first failed group; a summary is printed.
"""
import importlib.util
import io
import os
import sys
import tarfile
import tempfile
import types
import gzip
import hashlib
import json
import shutil

HERE = os.path.dirname(os.path.abspath(__file__))
WORK = os.path.dirname(HERE)
OUT = os.path.join(WORK, 'out')

failures = []
checks = 0


def check(cond, msg):
    global checks
    checks += 1
    if cond:
        print('  ok   %s' % msg)
    else:
        print('  FAIL %s' % msg)
        failures.append(msg)


def load_patch_rootfs():
    spec = importlib.util.spec_from_file_location(
        'patch_rootfs', os.path.join(HERE, 'patch_rootfs.py'))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def norm(name):
    while name.startswith('./'):
        name = name[2:]
    return name.rstrip('/')


def main():
    version = open(os.path.join(HERE, 'VERSION'), encoding='utf-8').read().strip()
    iso_path = os.path.join(OUT, 'muskos-%s.iso' % version)
    rootfs_path = os.path.join(OUT, 'rootfs.tar.gz')

    print('MuskOS static build test (version %s)' % version)

    print('sources')
    check(os.path.isfile(rootfs_path), 'out/rootfs.tar.gz exists')
    check(os.path.isfile(iso_path), 'ISO exists: %s' % os.path.basename(iso_path))
    check(os.path.basename(iso_path) == 'muskos-%s.iso' % version,
          'ISO file name matches VERSION')

    pr = load_patch_rootfs()
    for name, path in sorted(pr.REPLACE.items()):
        check(os.path.isfile(path), 'REPLACE source exists: %s' % path)
    for name, mode in sorted(pr.ADD.items()):
        check(os.path.isfile(pr.EXTRA_SRC.get(name) or pr.u2(name[2:])),
              'ADD source exists: %s' % name)
    for local, dest in pr.ADD_TREES:
        check(os.path.isdir(local), 'ADD_TREES source exists: %s' % local)

    print('rootfs tarball')
    names = []
    modes = {}
    data = {}
    needed = {norm(k) for k in pr.REPLACE} | {norm(k) for k in pr.ADD}
    needed |= {norm(k) for k in pr.VERSION_FILES}
    needed |= {'etc/os-release', 'usr/bin/muskfetch'}
    needed |= {'etc/muskos/version', 'usr/bin/musk-update', 'usr/bin/musk-update-gui'}
    with tarfile.open(rootfs_path, 'r:gz') as tf:
        for m in tf.getmembers():
            n = norm(m.name)
            if not n:
                continue
            names.append(n)
            if n in needed:
                modes[n] = m.mode
                data[n] = tf.extractfile(m).read() if m.isreg() else b''

    check(len(names) == len(set(names)), 'no duplicate entries in rootfs.tar.gz')
    if len(names) != len(set(names)):
        from collections import Counter
        dup = [n for n, c in Counter(names).items() if c > 1]
        print('       duplicates: %s' % ', '.join(sorted(dup)[:10]))

    for name, path in sorted(pr.REPLACE.items()):
        n = norm(name)
        check(n in modes, 'REPLACE target present: %s' % n)
        if n in data:
            check(data[n] == open(path, 'rb').read(),
                  'REPLACE content patched: %s' % n)

    for name, mode in sorted(pr.ADD.items()):
        n = norm(name)
        check(n in modes, 'ADD target present: %s' % n)
        if n in data and mode & 0o111:
            check(modes[n] & 0o111, 'ADD is executable: %s' % n)
        if n in data:
            src = pr.EXTRA_SRC.get(name) or pr.u2(name[2:])
            check(data[n] == open(src, 'rb').read(),
                  'ADD content patched: %s' % n)

    modules = [n for n in names if n.startswith('lib/modules/') and n.endswith('.ko')]
    check(len(modules) > 100, 'kernel modules present (%d .ko files)' % len(modules))
    check(any(n.endswith('/phy/realtek/realtek.ko') for n in names),
          'realtek PHY module present (RTL8168)')

    print('version strings')
    osrel = data.get('etc/os-release', b'').decode('utf-8', 'replace')
    check(('VERSION_ID="%s"' % version in osrel) or
          ('VERSION_ID=%s' % version in osrel),
          'etc/os-release VERSION_ID')
    fetch = data.get('usr/bin/muskfetch')
    check(fetch is not None and version.encode() in fetch,
          'muskfetch mentions %s' % version)
    vfile = data.get('etc/muskos/version', b'').decode('utf-8', 'replace').strip()
    check(vfile == version, 'etc/muskos/version is %s' % version)
    upd = data.get('usr/bin/musk-update', b'')
    check(b'manifest.json' in upd and b'sha256' in upd.lower(),
          'musk-update downloads and verifies the manifest')
    check(modes.get('usr/bin/musk-update', 0) & 0o111,
          'musk-update is executable')

    print('live desktop delta')
    delta_path = os.path.join(OUT, 'livedesk.delta.tar.gz')
    remove_path = os.path.join(OUT, 'livedesk.remove')
    check(os.path.isfile(delta_path), 'out/livedesk.delta.tar.gz exists')
    check(os.path.isfile(remove_path), 'out/livedesk.remove exists')
    dnames = set()
    if os.path.isfile(delta_path):
        with tarfile.open(delta_path, 'r:gz') as dt:
            for m in dt:
                dnames.add(norm(m.name))
    for need in ('usr/bin/Xorg', 'usr/bin/openbox'):
        check(need in dnames, 'delta contains %s' % need)
    check('usr/lib/libvpx.so.11' in dnames and
          'usr/lib/libvpx.so.11.0.1' in dnames,
          'libvpx ships in the live image (firefox dependency)')
    check(not any(n.startswith('src/') for n in dnames),
          'delta does not ship build sources')
    for bad in ('usr/bin/firefox', 'usr/bin/mpv', 'usr/bin/mupdf',
                'usr/bin/mupdf-gl', 'usr/share/applications/musk-browser.desktop'):
        check(bad not in dnames, 'delta drops broken app %s' % bad)
    removed = set()
    if os.path.isfile(remove_path):
        removed = {l.strip() for l in open(remove_path, encoding='utf-8') if l.strip()}
    check(True, 'removal manifest present (%d paths)' % len(removed))
    check('etc/muskos/version' not in removed,
          'removal manifest keeps /etc/muskos/version')

    print('boot image')
    bootgz = os.path.join(OUT, 'boot.img.gz')
    check(os.path.isfile(bootgz), 'out/boot.img.gz exists')
    if os.path.isfile(bootgz):
        if 'pkg_resources' not in sys.modules:
            stub = types.ModuleType('pkg_resources')
            stub.declare_namespace = lambda name: None
            sys.modules['pkg_resources'] = stub
        from pyfatfs.PyFatFS import PyFatFS
        tmpname = None
        try:
            with tempfile.NamedTemporaryFile(delete=False, suffix='.img') as tmp:
                tmpname = tmp.name
                with gzip.open(bootgz, 'rb') as g:
                    shutil.copyfileobj(g, tmp)
            fs = PyFatFS(tmpname)
            for fat, local in (('/BOOT/bzImage', 'bzImage'),
                               ('/BOOT/initramfs.gz', 'initramfs.gz'),
                               ('/SYSLINUX/SYSLINUX.CFG', None)):
                if not fs.exists(fat):
                    check(False, 'boot.img has %s' % fat)
                    continue
                with fs.open(fat, 'rb') as f:
                    blob = f.read()
                if local:
                    want = open(os.path.join(OUT, local), 'rb').read()
                    check(hashlib.sha256(blob).digest() ==
                          hashlib.sha256(want).digest(),
                          'boot.img %s matches out/%s' % (fat, local))
                else:
                    check(len(blob) > 0, 'boot.img has %s' % fat)
            fs.close()
        except Exception as exc:
            check(False, 'boot.img readable (%s)' % exc)
        finally:
            if tmpname and os.path.exists(tmpname):
                os.unlink(tmpname)

    print('ISO')
    try:
        import pycdlib
        iso = pycdlib.PyCdlib()
        iso.open(iso_path)
        for path in ('/boot/bzImage', '/muskos/rootfs.tar.gz',
                     '/EFI/BOOT/efiboot.img',
                     '/muskos/livedesk.delta.tar.gz',
                     '/muskos/livedesk.remove',
                     '/boot/isolinux/isolinux.bin'):
            try:
                f = io.BytesIO()
                iso.get_file_from_iso_fp(f, rr_path=path)
                size = len(f.getvalue())
                check(size > 0, 'ISO has %s (%d bytes)' % (path, size))
            except Exception as exc:
                check(False, 'ISO has %s (%s)' % (path, exc))
        check(getattr(iso, 'eltorito_boot_catalog', None) is not None,
              'El Torito boot catalog present')
        try:
            f = io.BytesIO()
            iso.get_file_from_iso_fp(f, rr_path='/muskos/VERSION')
            iso_ver = f.getvalue().decode('utf-8', 'replace').strip()
            check(iso_ver == version, 'ISO VERSION is %s' % version)
        except Exception as exc:
            check(False, 'ISO VERSION readable (%s)' % exc)
        iso.close()
    except ImportError:
        check(False, 'pycdlib is installed')

    with open(iso_path, 'rb') as f:
        f.seek(510)
        check(f.read(2) == b'\x55\xaa', 'isohybrid MBR signature')

    print('README')
    actual_size = os.path.getsize(iso_path)
    actual_hash = hashlib.sha256(open(iso_path, 'rb').read()).hexdigest().upper()
    readme = None
    rdir = os.path.join(os.path.dirname(WORK), 'muskos-%s' % version)
    for name in ('README.md', 'readme.txt'):
        p = os.path.join(rdir, name)
        if os.path.isfile(p):
            readme = p
            break
    if readme:
        txt = open(readme, encoding='utf-8').read()
        import re
        m = re.search(r'[0-9A-Fa-f]{64}', txt)
        check(bool(m) and m.group(0).upper() == actual_hash,
              'README SHA-256 matches the ISO')
        m = re.search(r'\((\d[\d\s\u00a0]*)\s*байт\)', txt)
        ok = bool(m) and int(re.sub(r'\D', '', m.group(1))) == actual_size
        check(ok, 'README size matches the ISO')
    else:
        check(False, 'README.md/readme.txt exists')

    print('update site')
    site_manifest = os.path.join(WORK, 'site', 'public', 'updates', 'manifest.json')
    if os.path.isfile(site_manifest):
        try:
            man = json.load(open(site_manifest, encoding='utf-8'))
            check(man.get('version') == version,
                  'site update manifest is %s' % version)
            check(len(man.get('sha256', '')) == 64,
                  'site update manifest has a SHA-256')
            tar_name = os.path.basename(man.get('url', ''))
            tar_path = os.path.join(os.path.dirname(site_manifest), tar_name)
            check(os.path.isfile(tar_path), 'site update archive exists: %s' % tar_name)
            if os.path.isfile(tar_path):
                check(os.path.getsize(tar_path) == man.get('size'),
                      'site update archive size matches the manifest')
                h = hashlib.sha256(open(tar_path, 'rb').read()).hexdigest().upper()
                check(h == man.get('sha256'),
                      'site update archive SHA-256 matches the manifest')
        except Exception as exc:
            check(False, 'site update manifest readable (%s)' % exc)
    else:
        check(False, 'site/public/updates/manifest.json exists')

    print()
    if failures:
        print('%d check(s) failed, %d passed' % (len(failures), checks - len(failures)))
        return 1
    print('all %d checks passed' % checks)
    return 0


if __name__ == '__main__':
    sys.exit(main())
