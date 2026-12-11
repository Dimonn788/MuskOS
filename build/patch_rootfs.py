#!/usr/bin/env python3
"""Patch MuskOS rootfs.tar.gz in place (streaming), preserving all tar metadata.

Replaces selected files with the patched versions from build/ and appends the
new desktop files that 0.4.4 adds.  Works on the raw tar stream, so symlinks,
device nodes and permissions stay exactly as in the original.
"""
import gzip
import io
import os
import time

HERE = os.path.dirname(os.path.abspath(__file__))
WORK = os.path.dirname(HERE)
ORIG = os.path.join(WORK, 'orig-iso', 'muskos', 'rootfs.tar.gz')
OUT = os.path.join(WORK, 'out', 'rootfs.tar.gz')
UI2 = os.path.join(HERE, 'ui2')

MTIME = 1764200000


def u2(p):
    return os.path.join(UI2, p.replace('/', os.sep))


# existing files that are replaced
REPLACE = {
    './usr/sbin/musk-install': os.path.join(HERE, 'musk-install'),
    './usr/sbin/musk-session': u2('usr/sbin/musk-session'),
    './usr/sbin/musk-boot': os.path.join(HERE, 'musk-boot'),
    './usr/bin/musk-x11': u2('usr/bin/musk-x11'),
    './usr/bin/musk-term': u2('usr/bin/musk-term'),
    './usr/bin/muskfiles': u2('usr/bin/musk-files'),
    './usr/bin/musk-net': u2('usr/bin/musk-net'),
    './usr/bin/musk-open': os.path.join(HERE, 'ui', 'musk-open'),
    './usr/share/muskos/editions/base-x.pkgs': u2('usr/share/muskos/editions/base-x.pkgs'),
    './usr/share/muskos/editions/standard.pkgs': u2('usr/share/muskos/editions/standard.pkgs'),
    './usr/share/muskos/editions/stream.pkgs': u2('usr/share/muskos/editions/stream.pkgs'),
}

# new files (path -> mode)
ADD = {
    './etc/muskos/theme.conf': 0o644,
    './etc/muskos/update.conf': 0o644,    './usr/bin/musk-apply-theme': 0o755,
    './usr/bin/musk-update': 0o755,
    './usr/bin/musk-update-gui': 0o755,
    './usr/bin/musk-menu': 0o755,
    './usr/bin/musk-power': 0o755,
    './usr/bin/musk-settings': 0o755,
    './usr/bin/musk-start': 0o755,
    './usr/bin/musk-sound': 0o755,
    './usr/bin/musk-pin': 0o755,
    './usr/bin/musk-calendar': 0o755,
    './usr/bin/musk-desktop': 0o755,
    './usr/bin/musk-files': 0o755,
    './usr/bin/musk-installer': 0o755,
    './usr/bin/musk-vpn': 0o755,
    './usr/bin/musk-browser': 0o755,
    './usr/bin/musk-shutdown': 0o755,
    './usr/bin/musk-browser-setup': 0o755,
    './usr/bin/musk-fix-modules': 0o755,
    './usr/libexec/muskos/xray': 0o755,
    './usr/libexec/muskos/geosite.dat': 0o644,
    './usr/libexec/muskos/geoip.dat': 0o644,
    './usr/bin/musk-gpu': 0o755,
    './usr/bin/musk-superkey': 0o755,
    './etc/muskos/panel.conf': 0o644,
    './usr/share/applications/musk-menu.desktop': 0o644,
    './usr/share/applications/musk-term.desktop': 0o644,
    './usr/share/applications/musk-files.desktop': 0o644,
    './usr/share/applications/musk-browser.desktop': 0o644,
    './usr/share/applications/musk-settings.desktop': 0o644,
    './usr/share/applications/musk-sound.desktop': 0o644,
    './usr/share/applications/musk-calendar.desktop': 0o644,
    './usr/share/applications/musk-installer.desktop': 0o644,
    './usr/share/applications/musk-vpn.desktop': 0o644,
    './usr/share/muskos/sounds/test.wav': 0o644,
    './usr/share/muskos/timezones.txt': 0o644,
    './usr/lib/firefox/distribution/policies.json': 0o644,
}
for _name in ('aurora', 'ember', 'graphite', 'ocean', 'musk',
              'midnight', 'sand', 'forest', 'violet', 'ice'):
    ADD['./usr/share/muskos/wallpapers/%s.png' % _name] = 0o644
for _set in ('icons', 'icons-dark', 'icons-light'):
    _dir = u2('usr/share/muskos/' + _set)
    for _name in sorted(os.listdir(_dir)):
        if _name.endswith('.png'):
            ADD['./usr/share/muskos/%s/%s' % (_set, _name)] = 0o644
_btns = u2('usr/share/muskos/openbox-buttons')
for _name in sorted(os.listdir(_btns)):
    if _name.endswith('.xbm'):
        ADD['./usr/share/muskos/openbox-buttons/%s' % _name] = 0o644

# directories created by the new files
NEW_DIRS = (
    './usr/share/applications',
    './usr/share/muskos/wallpapers',
    './usr/share/muskos/icons',
    './usr/share/muskos/icons-dark',
    './usr/share/muskos/icons-light',
    './usr/share/muskos/openbox-buttons',
    './usr/share/muskos/sounds',
    './usr/libexec',
    './usr/libexec/muskos',
    './usr/lib/firefox',
    './usr/lib/firefox/distribution',
)

# whole trees copied from build/ into the rootfs (kernel modules since 0.4.4)
ADD_TREES = [
    (os.path.join(HERE, 'kernel', 'lib', 'modules'), './lib/modules'),
    (os.path.join(HERE, 'firmware', 'lib', 'firmware'), './lib/firmware'),
]


# files that live outside build/ui2 (large third-party binaries)
EXTRA_SRC = {
    './usr/libexec/muskos/xray': os.path.join(HERE, 'vpn', 'xray'),
    './usr/libexec/muskos/geosite.dat': os.path.join(HERE, 'vpn', 'geosite.dat'),
    './usr/libexec/muskos/geoip.dat': os.path.join(HERE, 'vpn', 'geoip.dat'),
}


def collect_tree(local, dest):
    dirs, files = [], []
    for root, dnames, fnames in os.walk(local):
        dnames.sort()
        fnames.sort()
        rel = os.path.relpath(root, local).replace(os.sep, '/')
        base = dest if rel == '.' else dest + '/' + rel
        dirs.append(base)
        for f in fnames:
            full = os.path.join(root, f)
            with open(full, 'rb') as fh:
                files.append((base + '/' + f, fh.read()))
    return dirs, files

VERSION_FILES = {
    './etc/os-release', './etc/motd', './etc/issue',
    './usr/bin/muskfetch', './usr/bin/muskdesk', './usr/bin/muskdesk-legacy',
}
VERSION = open(os.path.join(HERE, 'VERSION'), encoding='utf-8').read().strip()
VERSION_B = VERSION.encode('utf-8')


def parse_octal(field):
    field = field.split(b'\0', 1)[0].strip()
    if not field:
        return 0
    try:
        return int(field, 8)
    except ValueError:
        return 0


def set_octal(header, offset, length, value):
    text = ('%0*o' % (length - 1, value)).encode('ascii')
    header[offset:offset + length - 1] = text
    header[offset + length - 1:offset + length] = b'\0'


def fix_checksum(header):
    header[148:156] = b' ' * 8
    chk = sum(header) & 0o777777
    header[148:156] = ('%06o' % chk).encode('ascii') + b'\0 '


def tar_header(name, size, mode, typeflag=b'0'):
    header = bytearray(512)
    raw = name.encode('utf-8')
    if len(raw) > 100:
        raise SystemExit('patch_rootfs: tar path longer than 100 bytes: %s' % name)
    header[0:len(raw)] = raw
    set_octal(header, 100, 8, mode)
    set_octal(header, 108, 8, 0)
    set_octal(header, 116, 8, 0)
    set_octal(header, 124, 12, size)
    set_octal(header, 136, 12, MTIME)
    header[148:156] = b' ' * 8
    header[156:157] = typeflag
    header[257:263] = b'ustar\0'
    header[263:265] = b'00'
    header[265:269] = b'root'
    header[297:301] = b'root'
    fix_checksum(header)
    return bytes(header)


def need(path):
    """Fail early with a clear message instead of a traceback deep in the build."""
    if not os.path.isfile(path):
        raise SystemExit('patch_rootfs: missing source file: %s' % path)
    return path


def main():
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    dup = set(REPLACE) & set(ADD)
    if dup:
        raise SystemExit('patch_rootfs: path is both REPLACE and ADD: %s' %
                         ', '.join(sorted(dup)))
    for local, dest in ADD_TREES:
        if not os.path.isdir(local):
            raise SystemExit('patch_rootfs: missing ADD_TREES source: %s' % local)
    replacements = {name: open(need(path), 'rb').read()
                    for name, path in REPLACE.items()}
    additions = {name: (open(EXTRA_SRC.get(name) or need(u2(name[2:])), 'rb').read(), mode)
                 for name, mode in ADD.items()}
    additions['./etc/muskos/version'] = (VERSION_B + b'\n', 0o644)

    raw = gzip.open(ORIG, 'rb').read()
    out = io.BytesIO()
    pos = 0
    pending_name = None
    pending_link = None
    changed = []
    present = set()
    add_emitted = set()
    version_changed = 0

    while pos + 512 <= len(raw):
        header = bytearray(raw[pos:pos + 512])
        if header == b'\0' * 512:
            break
        name = header[0:100].split(b'\0', 1)[0].decode('utf-8', 'replace')
        prefix = header[345:500].split(b'\0', 1)[0].decode('utf-8', 'replace')
        size = parse_octal(header[124:136])
        typeflag = header[156:157]
        data = raw[pos + 512:pos + 512 + size]
        pad = (512 - size % 512) % 512
        trailing = raw[pos + 512 + size:pos + 512 + size + pad]

        if typeflag == b'L':          # GNU long name
            pending_name = data.split(b'\0', 1)[0].decode('utf-8', 'replace')
            out.write(header); out.write(data); out.write(trailing)
            pos += 512 + size + pad
            continue
        if typeflag == b'K':          # GNU long link name
            pending_link = data.split(b'\0', 1)[0].decode('utf-8', 'replace')
            out.write(header); out.write(data); out.write(trailing)
            pos += 512 + size + pad
            continue

        if pending_name is not None:
            effective = pending_name
            pending_name = None
        elif prefix:
            effective = prefix + '/' + name
        else:
            effective = name
        present.add(effective.rstrip('/'))

        new_data = None
        new_mode = None
        if effective in replacements:
            new_data = replacements[effective]
            changed.append(effective)
        elif effective in additions:
            new_data, new_mode = additions[effective]
            add_emitted.add(effective)
            changed.append(effective + ' (replaced)')
        elif effective in VERSION_FILES:
            new_data = data.replace(b'0.4.4', VERSION_B)
            new_data = new_data.replace(b'0.4.0', VERSION_B)
            new_data = new_data.replace(b'0.5.0', VERSION_B)
            new_data = new_data.replace(b'0.4 (', b'0.5 (')
            new_data = new_data.replace(b'Harrier', b'Renew')
            new_data = new_data.replace(b'Kestrel', b'Renew')
            new_data = new_data.replace(b'https://muskos.invalid/',
                                        b'https://github.com/Dimonn788/MuskOS')
            if new_data != data:
                changed.append(effective + ' (version)')
                version_changed += 1
            else:
                new_data = None

        if new_data is not None:
            header = bytearray(header)
            set_octal(header, 124, 12, len(new_data))
            if new_mode is not None:
                set_octal(header, 100, 8, new_mode)
            fix_checksum(header)
            out.write(header)
            out.write(new_data)
            out.write(b'\0' * ((512 - len(new_data) % 512) % 512))
        else:
            out.write(header)
            out.write(data)
            out.write(trailing)
        pos += 512 + size + pad

    missing = set(REPLACE) - present
    if missing:
        raise SystemExit(
            'patch_rootfs: these files were not found in the tarball:\n  ' +
            '\n  '.join(sorted(missing)))

    # append the new desktop files (and any missing directories)
    for d in NEW_DIRS:
        if d.rstrip('/') not in present:
            out.write(tar_header(d, 0, 0o755, b'5'))
    for name in sorted(additions):
        if name in add_emitted:
            continue
        data, mode = additions[name]
        out.write(tar_header(name, len(data), mode))
        out.write(data)
        out.write(b'\0' * ((512 - len(data) % 512) % 512))
        changed.append(name + ' (new)')

    if version_changed == 0:
        print('warning: no version strings were updated in',
              ', '.join(sorted(VERSION_FILES)))

    # append whole trees (kernel modules)
    tree_dirs, tree_files = [], []
    for local, dest in ADD_TREES:
        d, f = collect_tree(local, dest)
        tree_dirs += d
        tree_files += f
    for d in sorted(set(tree_dirs), key=lambda n: (n.count('/'), n)):
        if d.rstrip('/') not in present:
            out.write(tar_header(d, 0, 0o755, b'5'))
            present.add(d.rstrip('/'))
    for name, data in tree_files:
        if name in present:
            continue
        out.write(tar_header(name, len(data), 0o644))
        out.write(data)
        out.write(b'\0' * ((512 - len(data) % 512) % 512))
    changed.append('%d kernel modules (new)' % len(tree_files))

    out.write(b'\0' * 1024)
    payload = out.getvalue()

    tmp = OUT + '.tmp'
    with gzip.GzipFile(tmp, 'wb', compresslevel=9, mtime=0) as f:
        f.write(payload)
    os.replace(tmp, OUT)

    print('patched rootfs.tar.gz ->', OUT)
    for c in changed:
        print('  ', c)
    print('  size:', os.path.getsize(OUT))


if __name__ == '__main__':
    main()
