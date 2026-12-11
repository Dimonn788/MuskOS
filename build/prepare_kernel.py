#!/usr/bin/env python3
"""Prepare build/kernel/ from an Alpine linux-lts APK.

MuskOS used to ship a monolithic 6.18.0-musk kernel with no sound support at
all (CONFIG_MODULES=n, CONFIG_SND unset).  Since 0.4.4 the ISO ships the
Alpine linux-lts kernel (6.18.65-0-lts), which is modular, so we extract only
the modules we need:

  * storage/input/video: virtio, AHCI/ATA, SCSI disk + CD-ROM, ext4, iso9660,
    evdev/usbhid, VirtualBox vboxvideo;
  * sound: Intel HDA (+ the codec modules for QEMU's ALC885 and VirtualBox's
    STAC9221), Intel8x0/AC'97 and USB audio.

Usage:
    python prepare_kernel.py [path/to/linux-lts-*.apk]

The APK can be downloaded from
https://dl-cdn.alpinelinux.org/alpine/v3.24/main/x86_64/linux-lts-6.18.65-r0.apk
"""
import os
import re
import gzip
import shutil
import sys
import tarfile

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, 'kernel')
MODVER = '6.18.65-0-lts'
MODROOT = 'lib/modules/' + MODVER

SEEDS = '''
virtio_pci virtio_blk ahci ata_piix sd_mod sr_mod cdrom isofs ext4
nvme nvme_core t10-pi sdhci sdhci-pci sdhci-acpi mmc_core mmc_block
hv_storvsc vmw_pvscsi i2c-hid hid-multitouch
vfat fat msdos exfat ntfs3 nls_cp437 nls_iso8859-1 nls_ascii nls_utf8
tun
vboxvideo vmwgfx bochs virtio-gpu
i915 amdgpu radeon nouveau
drm_ttm_helper ttm drm_exec drm_suballoc_helper drm_display_helper
drm_kms_helper drm_buddy gpu-sched i2c-algo-bit video backlight cec
evdev usbhid hid-generic xhci-pci ehci-pci ohci-pci uhci-hcd usb-storage uas
psmouse mousedev
mii realtek e100 e1000 e1000e igb igc ixgbe ixgbevf i40e iavf ice igbvf
r8169 8139too 8139cp atp
tg3 bnx2 bnx2x b44 bnxt_en
sky2 skge
atl1 atl1c atl1e alx atl2
via-rhine via-velocity
sis900 sis190
forcedeth natsemi ns83820
tulip de2104x dmfe sundance dl2k jme r6040 epic100 ne2k-pci 8390 pcnet32
atlantic
usbnet r8152 r8153_ecm ax88179_178a asix cdc_ether cdc_ncm rndis_host
lan78xx smsc95xx smsc75xx dm9601 mcs7830
virtio_net vmxnet3 hv_netvsc af_packet
snd-hda-intel snd-hda-codec-idt snd-hda-codec-hdmi snd-hda-codec-analog
snd-hda-codec-via snd-hda-codec-conexant snd-hda-codec-generic
snd-hda-codec-alc260 snd-hda-codec-alc262 snd-hda-codec-alc268
snd-hda-codec-alc269 snd-hda-codec-alc662 snd-hda-codec-alc680
snd-hda-codec-alc861 snd-hda-codec-alc861vd snd-hda-codec-alc880
snd-hda-codec-alc882 snd-hda-codec-realtek-lib
snd-intel8x0 snd-ac97-codec snd-usb-audio snd-usbmidi-lib
'''.split()

EXTRA = ['modules.builtin', 'modules.alias', 'modules.softdep',
         'modules.devname']


def main():
    apk = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        os.environ.get('TEMP', '/tmp'), 'kpkg', 'linux-lts.apk')
    if not os.path.isfile(apk):
        raise SystemExit('APK not found: %s' % apk)

    tar = tarfile.open(apk, 'r:*')
    global MODVER, MODROOT
    ver = None
    for n in tar.getnames():
        if n.startswith('lib/modules/') and n.endswith('/modules.dep'):
            ver = n.split('/')[2]
            break
    if not ver:
        raise SystemExit('APK has no lib/modules/*/modules.dep: %s' % apk)
    MODVER = ver
    MODROOT = 'lib/modules/' + MODVER
    dep = tar.extractfile(MODROOT + '/modules.dep').read().decode()

    deps = {}
    for line in dep.splitlines():
        if not line.strip():
            continue
        key, val = line.split(':', 1)
        deps[key.strip()] = [x.strip() for x in val.split() if x.strip()]

    byname = {}
    for path in deps:
        name = re.sub(r'\.ko(\.gz)?$', '', path.split('/')[-1])
        byname.setdefault(name, []).append(path)

    selected = set()
    missing = []

    def add(path):
        if path in selected:
            return
        selected.add(path)
        for child in deps.get(path, []):
            add(child)

    for seed in SEEDS:
        paths = byname.get(seed)
        if not paths:
            missing.append(seed)
            continue
        for path in paths:
            add(path)
    if missing:
        print('warning: no module for:', ' '.join(missing))

    if os.path.isdir(OUT):
        shutil.rmtree(OUT)
    os.makedirs(os.path.join(OUT, 'lib/modules', MODVER))

    def put(member, dest):
        os.makedirs(os.path.dirname(dest), exist_ok=True)
        with open(dest, 'wb') as f:
            f.write(tar.extractfile(member).read())

    put('boot/vmlinuz-lts', os.path.join(OUT, 'vmlinuz'))

    # The Alpine modules are gzip-compressed (.ko.gz) because Alpine always
    # ships kmod.  MuskOS uses busybox modprobe (initramfs and installed
    # system), which does not decompress modules, so store them uncompressed
    # and rewrite the dependency files accordingly.  The surrounding archive
    # (initramfs, rootfs.tar.gz) is gzip-compressed anyway, so the ISO does
    # not grow.
    total = 0
    for path in sorted(selected):
        member = MODROOT + '/' + path
        data = tar.extractfile(member).read()
        if path.endswith('.ko.gz'):
            data = gzip.decompress(data)
            path = path[:-3]
        dest = os.path.join(OUT, 'lib/modules', MODVER, path)
        os.makedirs(os.path.dirname(dest), exist_ok=True)
        with open(dest, 'wb') as f:
            f.write(data)
        total += len(data)

    # A filtered modules.dep: modprobe only needs the lines of modules we ship.
    def plain(p):
        return p[:-3] if p.endswith('.ko.gz') else p

    lines = []
    for path in sorted(selected):
        children = [plain(d) for d in deps.get(path, []) if d in selected]
        lines.append(plain(path) + ':' +
                     (' ' + ' '.join(children) if children else ''))
    with open(os.path.join(OUT, 'lib/modules', MODVER, 'modules.dep'), 'w',
              newline='\n') as f:
        f.write('\n'.join(lines) + '\n')

    for name in EXTRA:
        member = MODROOT + '/' + name
        try:
            data = tar.extractfile(member).read()
        except KeyError:
            continue
        data = data.replace(b'.ko.gz', b'.ko')
        with open(os.path.join(OUT, 'lib/modules', MODVER, name), 'wb') as f:
            f.write(data)

    print('kernel: %s (%d bytes)' % (
        os.path.join(OUT, 'vmlinuz'), os.path.getsize(os.path.join(OUT, 'vmlinuz'))))
    print('modules: %d files, %d bytes' % (len(selected), total))


if __name__ == '__main__':
    main()
