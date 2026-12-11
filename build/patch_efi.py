#!/usr/bin/env python3
"""Copy the embedded UEFI boot image to out/.

The image's GRUB config already asks for `video=Virtual-1:1920x1080`, which
is what MuskOS 0.4.4 wants: VirtualBox's vboxvideo connector is called
Virtual-1, so a UEFI VirtualBox gets a 1920x1080 framebuffer.  Other drivers
(including QEMU's) ignore an unknown connector name and keep the firmware
mode, so the option is harmless there.  The file is copied byte-for-byte to
keep every offset inside the FAT image and the El Torito boot record intact.
"""
import os
import shutil

HERE = os.path.dirname(os.path.abspath(__file__))
WORK = os.path.dirname(HERE)
SRC = os.path.join(WORK, 'orig-iso', 'EFI', 'BOOT', 'efiboot.img')
OUT = os.path.join(WORK, 'out', 'efiboot.img')


def main():
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    shutil.copyfile(SRC, OUT)
    data = open(OUT, 'rb').read()
    print('copied %s (%d bytes, %d x video=Virtual-1:1920x1080)' % (
        OUT, len(data), data.count(b'video=Virtual-1:1920x1080')))


if __name__ == '__main__':
    main()
