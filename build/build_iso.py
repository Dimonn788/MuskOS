#!/usr/bin/env python3
"""Build muskos-<VERSION>.iso by updating the original 0.4.0 ISO in place.

Opening the original image (instead of creating a new ISO from scratch) keeps
its El Torito BIOS/UEFI boot structures, hybrid MBR, Joliet and Rock Ridge
trees exactly as shipped.

The live desktop is shipped as a delta over muskos/rootfs.tar.gz
(build/make_livedesk.py); both are validated before the ISO is written, and
the result is written to a temporary file first.
"""
import gzip
import os
import tarfile

import pycdlib

HERE = os.path.dirname(os.path.abspath(__file__))
WORK = os.path.dirname(HERE)
ORIG = os.path.join(WORK, '..', 'muskos-0.4.0', 'muskos-0.4.0.iso')
ORIG = os.path.normpath(ORIG)
VERSION_FILE = os.path.join(HERE, 'VERSION')
VERSION = open(VERSION_FILE, encoding='utf-8').read().strip()
OUT = os.path.join(WORK, 'out', 'muskos-%s.iso' % VERSION)

FILES = {
    '/boot/bzImage': os.path.join(HERE, 'kernel', 'vmlinuz'),
    '/boot/initramfs.gz': os.path.join(WORK, 'out', 'initramfs.gz'),
    '/boot/isolinux/isolinux.cfg': os.path.join(HERE, 'isolinux.cfg'),
    '/EFI/BOOT/efiboot.img': os.path.join(WORK, 'out', 'efiboot.img'),
    '/muskos/rootfs.tar.gz': os.path.join(WORK, 'out', 'rootfs.tar.gz'),
    '/muskos/boot.img.gz': os.path.join(WORK, 'out', 'boot.img.gz'),
}

# The live desktop as a delta over /muskos/rootfs.tar.gz (see
# build/make_livedesk.py).  The initramfs unpacks rootfs.tar.gz, removes the
# paths listed in livedesk.remove (base files that the live image deletes or
# replaces with another type) and then applies the delta.
LIVEDESK = os.path.join(WORK, 'out', 'livedesk.delta.tar.gz')
LIVEDESK_REMOVE = os.path.join(WORK, 'out', 'livedesk.remove')


def check_file(path, what):
    if not os.path.isfile(path):
        raise SystemExit('build_iso: missing %s (%s)' % (what, path))
    if os.path.getsize(path) == 0:
        raise SystemExit('build_iso: empty %s (%s)' % (what, path))


def check_livedesk(path):
    check_file(path, 'live desktop delta')
    size = os.path.getsize(path)
    if size < 1024 * 1024:
        raise SystemExit('build_iso: live desktop delta is too small (%d bytes)' % size)
    if not path.endswith('.gz'):
        raise SystemExit('build_iso: live desktop delta must be gzip-compressed')
    with open(path, 'rb') as f:
        if f.read(2) != b'\x1f\x8b':
            raise SystemExit('build_iso: live desktop delta is not gzip')
    names = set()
    with tarfile.open(path, 'r:gz') as tf:
        for m in tf:
            names.add(m.name.lstrip('./'))
    for need in ('usr/bin/Xorg', 'usr/bin/openbox'):
        if need not in names:
            raise SystemExit('build_iso: live desktop delta lacks %s' % need)
    print('  live delta: %d entries, %.1f MiB' % (len(names), size / 1048576.0))


def check_version():
    if VERSION != open(VERSION_FILE, encoding='utf-8').read().strip():
        raise SystemExit('build_iso: VERSION mismatch')
    for path in ('/etc/os-release',):
        pass


def build_id():
    """Short content id of the system payload (not of the ISO container).

    The ISO embeds its own version, so a hash of the finished ISO could never
    be part of that ISO.  The payload (rootfs + live delta) is stable and
    changes with every build, which is exactly what the update channel needs.
    """
    import hashlib
    h = hashlib.sha256()
    for p in (os.path.join(WORK, 'out', 'rootfs.tar.gz'), LIVEDESK):
        with open(p, 'rb') as f:
            while True:
                b = f.read(1024 * 1024)
                if not b:
                    break
                h.update(b)
    return h.hexdigest().upper()[-4:]


def main():
    for iso_path, local in FILES.items():
        check_file(local, iso_path)
    check_livedesk(LIVEDESK)
    check_file(LIVEDESK_REMOVE, 'live desktop removal manifest')
    check_version()

    bid = build_id()
    bid_path = os.path.join(WORK, 'out', 'build-id')
    with open(bid_path, 'w', encoding='utf-8', newline='\n') as f:
        f.write(bid + '\n')
    print('  build id: %s' % bid)

    iso = pycdlib.PyCdlib()
    iso.open(ORIG)
    for iso_path, local in FILES.items():
        iso.update_file_contents(local, rr_path=iso_path)
        print('  updated %-30s %10d bytes' % (iso_path, os.path.getsize(local)))
    iso.update_file_contents(VERSION_FILE, rr_path='/muskos/VERSION')
    print('  updated /muskos/VERSION')
    iso.add_file(bid_path, iso_path='/MUSKOS/BUILDID.TXT;1',
                 rr_name='build-id', joliet_path='/muskos/build-id')
    print('  added   /muskos/build-id             %s' % bid)

    iso.add_file(LIVEDESK, iso_path='/MUSKOS/LDELTA.TGZ;1',
                 rr_name='livedesk.delta.tar.gz',
                 joliet_path='/muskos/livedesk.delta.tar.gz')
    print('  added   /muskos/livedesk.delta.tar.gz  %10d bytes' %
          os.path.getsize(LIVEDESK))
    iso.add_file(LIVEDESK_REMOVE, iso_path='/MUSKOS/LDELREM.TXT;1',
                 rr_name='livedesk.remove',
                 joliet_path='/muskos/livedesk.remove')
    print('  added   /muskos/livedesk.remove       %10d bytes' %
          os.path.getsize(LIVEDESK_REMOVE))

    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    tmp = OUT + '.tmp'
    iso.write(tmp)
    iso.close()
    os.replace(tmp, OUT)

    size = os.path.getsize(OUT)
    import hashlib
    digest = hashlib.sha256(open(OUT, 'rb').read()).hexdigest().upper()
    sums = os.path.join(os.path.dirname(OUT), 'SHA256SUMS')
    with open(sums, 'w', encoding='utf-8', newline='\n') as f:
        f.write('%s  %s\n' % (digest, os.path.basename(OUT)))
    readme = None
    rdir = os.path.join(os.path.dirname(WORK), 'muskos-%s' % VERSION)
    for name in ('README.md', 'readme.txt'):
        p = os.path.join(rdir, name)
        if os.path.isfile(p):
            readme = p
            break
    if readme:
        import re
        txt = open(readme, encoding='utf-8').read()
        txt = re.sub(r'\(\d[\d\s\u00a0]*\s*байт\)',
                     '(%s байт)' % format(size, ',d').replace(',', ' '),
                     txt, count=1)
        txt = re.sub(r'[0-9A-Fa-f]{64}', digest, txt, count=1)
        with open(readme, 'w', encoding='utf-8', newline='\n') as f:
            f.write(txt)
    print('built', OUT, size, 'bytes')
    print('sha256', digest)


if __name__ == '__main__':
    main()
