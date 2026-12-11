#!/usr/bin/env python3
"""Patch the initramfs cpio.gz: replace a few files and add the kernel modules.

Every other entry is kept byte-for-byte (directories, symlinks, device nodes,
ownership, modes).  New entries are appended in cpio "newc" format just before
the trailer; parent directories are created first.
"""
import gzip
import io
import os

HERE = os.path.dirname(os.path.abspath(__file__))
WORK = os.path.dirname(HERE)
ORIG = os.path.join(WORK, 'orig-iso', 'boot', 'initramfs.gz')
OUT = os.path.join(WORK, 'out', 'initramfs.gz')

REPLACE = {
    'init': os.path.join(HERE, 'init'),
    'usr/sbin/musk-install': os.path.join(HERE, 'musk-install'),
    'usr/sbin/musk-session': os.path.join(HERE, 'ui2', 'usr', 'sbin', 'musk-session'),
    'usr/sbin/musk-boot': os.path.join(HERE, 'musk-boot'),
    'usr/bin/musk-x11': os.path.join(HERE, 'ui2', 'usr', 'bin', 'musk-x11'),
    'usr/bin/musk-net': os.path.join(HERE, 'ui2', 'usr', 'bin', 'musk-net'),
    'usr/share/muskos/editions/base-x.pkgs': os.path.join(
        HERE, 'ui2', 'usr', 'share', 'muskos', 'editions', 'base-x.pkgs'),
}

# (local directory, path inside the initramfs)
ADD_TREES = [
    (os.path.join(HERE, 'kernel', 'lib', 'modules'), 'lib/modules'),
    (os.path.join(HERE, 'firmware', 'lib', 'firmware'), 'lib/firmware'),
]

# single files: path inside the initramfs -> local path
ADD_FILES = {
    'usr/bin/musk-live': os.path.join(HERE, 'ui2', 'usr', 'bin', 'musk-live'),
    'usr/bin/musk-net': os.path.join(HERE, 'ui2', 'usr', 'bin', 'musk-net'),
    'usr/bin/musk-installer': os.path.join(
        HERE, 'ui2', 'usr', 'bin', 'musk-installer'),
    'usr/share/muskos/musk-font.bin': os.path.join(
        HERE, 'ui2', 'usr', 'share', 'muskos', 'musk-font.bin'),
}
EXEC_FILES = {'usr/bin/musk-live', 'usr/bin/musk-net', 'usr/bin/musk-installer'}

MAGIC = b'070701'


def field(buf, off, size):
    return int(buf[off:off + size], 16)


def newc(name, mode, data, ino):
    name_b = name.encode('utf-8') + b'\0'
    header = '%s%08x%08x%08x%08x%08x%08x%08x%08x%08x%08x%08x%08x' % (
        '070701', ino, mode, 0, 0, 2 if (mode & 0o170000) == 0o040000 else 1,
        0, len(data), 0, 0, 0, 0, len(name_b))
    header = header.encode('ascii')
    assert len(header) == 102
    chk = sum(header) + sum(name_b)
    header += ('%08x' % (chk & 0xffffffff)).encode('ascii')
    out = header + name_b
    out += b'\0' * ((4 - len(out) % 4) % 4)
    out += data
    out += b'\0' * ((4 - len(data) % 4) % 4)
    return out


def collect_tree(local, dest):
    """Return (dirs, files) as lists of (name, data) in cpio order."""
    dirs, files = [], []
    for root, dnames, fnames in os.walk(local):
        dnames.sort()
        fnames.sort()
        rel = os.path.relpath(root, local).replace(os.sep, '/')
        base = dest if rel == '.' else dest + '/' + rel
        dirs.append(base + '/')
        for f in fnames:
            full = os.path.join(root, f)
            with open(full, 'rb') as fh:
                files.append((base + '/' + f, fh.read()))
    return dirs, files


def main():
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    for name, path in REPLACE.items():
        if not os.path.isfile(path):
            raise SystemExit('patch_initramfs: missing REPLACE source: %s' % path)
    for local, dest in ADD_TREES:
        if not os.path.isdir(local):
            raise SystemExit('patch_initramfs: missing ADD_TREES source: %s' % local)
    for dest, local in ADD_FILES.items():
        if not os.path.isfile(local):
            raise SystemExit('patch_initramfs: missing ADD source: %s' % local)
    replacements = {k: open(v, 'rb').read() for k, v in REPLACE.items()}

    new_dirs, new_files = [], []
    for local, dest in ADD_TREES:
        d, f = collect_tree(local, dest)
        new_dirs += d
        new_files += f
    for dest, local in ADD_FILES.items():
        with open(local, 'rb') as fh:
            new_files.append((dest, fh.read()))

    raw = gzip.open(ORIG, 'rb').read()
    out = io.BytesIO()
    pos = 0
    changed = []
    present = set()
    ino = 900000

    def emit_additions():
        nonlocal ino
        # directories first, shortest paths first so parents exist
        for name in sorted(set(new_dirs), key=lambda n: (n.count('/'), n)):
            if name.rstrip('/') in present:
                continue
            out.write(newc(name, 0o040755, b'', ino))
            ino += 1
        for name, data in new_files:
            if name in present:
                continue
            mode = 0o100755 if name in EXEC_FILES else 0o100644
            out.write(newc(name, mode, data, ino))
            ino += 1

    while pos + 110 <= len(raw):
        if raw[pos:pos + 6] != MAGIC:
            raise SystemExit('bad cpio magic at %d' % pos)
        header = bytearray(raw[pos:pos + 110])
        namesize = field(header, 94, 8)
        filesize = field(header, 54, 8)
        name_bytes = raw[pos + 110:pos + 110 + namesize]
        name = name_bytes.split(b'\0', 1)[0].decode('utf-8', 'replace')
        if name == 'TRAILER!!!':
            emit_additions()
            out.write(header)
            out.write(name_bytes)
            break
        present.add(name.rstrip('/'))
        # the name field is padded to a 4-byte boundary before the data
        data_start = (pos + 110 + namesize + 3) & ~3
        name_pad = data_start - (pos + 110 + namesize)
        data = raw[data_start:data_start + filesize]
        after = data_start + filesize
        after += (4 - after % 4) % 4
        next_pos = after

        if name in replacements:
            new_data = replacements[name]
            header = bytearray(header)
            header[54:62] = ('%08x' % len(new_data)).encode('ascii')
            # checksum covers the header (with check=0) plus the name field
            header[102:110] = b'0' * 8
            chk = sum(header) + sum(name_bytes)
            chk &= 0xffffffff
            header[102:110] = ('%08x' % chk).encode('ascii')
            out.write(header)
            out.write(name_bytes)
            out.write(b'\0' * name_pad)
            out.write(new_data)
            out.write(b'\0' * ((4 - len(new_data) % 4) % 4))
            changed.append(name)
        else:
            out.write(raw[pos:next_pos])
        pos = next_pos

    # keep the original 512-byte alignment tail if present
    payload = out.getvalue()
    payload += b'\0' * ((512 - len(payload) % 512) % 512)

    missing = set(REPLACE) - set(changed)
    if missing:
        raise SystemExit(
            'patch_initramfs: these files were not found in the initramfs:\n  ' +
            '\n  '.join(sorted(missing)))

    tmp = OUT + '.tmp'
    with gzip.GzipFile(tmp, 'wb', compresslevel=9, mtime=0) as f:
        f.write(payload)
    os.replace(tmp, OUT)

    print('patched initramfs.gz ->', OUT)
    print('  replaced:', ', '.join(changed))
    print('  added: %d directories, %d files' % (len(new_dirs), len(new_files)))
    print('  size:', os.path.getsize(OUT))


if __name__ == '__main__':
    main()
