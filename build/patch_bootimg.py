#!/usr/bin/env python3
"""Patch the 256 MiB FAT32 boot image inside boot.img.gz.

Replaces the boot loader configs and the initramfs with the current versions.
The FAT32 filesystem itself (and therefore syslinux's ldlinux.sys) is kept.
"""
import gzip
import os
import shutil
import sys
import types

HERE = os.path.dirname(os.path.abspath(__file__))
WORK = os.path.dirname(HERE)
SRC_GZ = os.path.join(WORK, 'orig-iso', 'muskos', 'boot.img.gz')
OUT_IMG = os.path.join(WORK, 'out', 'boot.img')
OUT_GZ = os.path.join(WORK, 'out', 'boot.img.gz')

# pyfatfs depends on the old pkg_resources namespace helper
if 'pkg_resources' not in sys.modules:
    stub = types.ModuleType('pkg_resources')
    stub.declare_namespace = lambda name: None
    sys.modules['pkg_resources'] = stub

from pyfatfs.PyFatFS import PyFatFS  # noqa: E402

FILES = {
    '/SYSLINUX/SYSLINUX.CFG': os.path.join(HERE, 'syslinux.cfg'),
    '/BOOT/GRUB/GRUB.CFG': os.path.join(HERE, 'grub.cfg'),
    '/BOOT/initramfs.gz': os.path.join(WORK, 'out', 'initramfs.gz'),
    '/BOOT/bzImage': os.path.join(HERE, 'kernel', 'vmlinuz'),
}


def main():
    os.makedirs(os.path.dirname(OUT_IMG), exist_ok=True)
    print('decompressing boot.img.gz ...')
    with gzip.open(SRC_GZ, 'rb') as f, open(OUT_IMG, 'wb') as o:
        shutil.copyfileobj(f, o, 1024 * 1024)

    fs = PyFatFS(OUT_IMG, read_only=False)
    for path, local in FILES.items():
        data = open(local, 'rb').read()
        if fs.exists(path):
            fs.remove(path)          # pyfatfs cannot truncate an existing chain
        with fs.open(path, 'wb') as f:
            f.write(data)
        print('  wrote %-24s %8d bytes' % (path, len(data)))
    fs.close()

    with open(OUT_IMG, 'rb') as f, gzip.GzipFile(OUT_GZ, 'wb', compresslevel=9, mtime=0) as o:
        shutil.copyfileobj(f, o, 1024 * 1024)

    # keep the plain kernel next to the images: test_boot boots it directly
    shutil.copyfile(os.path.join(HERE, 'kernel', 'vmlinuz'),
                    os.path.join(WORK, 'out', 'bzImage'))

    print('patched boot.img.gz ->', OUT_GZ, os.path.getsize(OUT_GZ), 'bytes')


if __name__ == '__main__':
    main()
