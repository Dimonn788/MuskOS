#!/usr/bin/env python3
"""Headless boot and install test for MuskOS (optional: needs QEMU).

    python build/test_boot.py

Runs, with the serial console captured to out/test/:
  1. live ISO boot through the BIOS boot loader (-cdrom, the real ISO path);
  2. an unattended "Live" install from the ISO into a fresh qcow2
     (muskos.autotest=live) — this is the install-mode path of P0-1;
  3. a boot of the installed disk with the same kernel/initramfs;
  4. optionally a UEFI boot with OVMF (screenshot only: the EFI GRUB stub does
     not write to the serial console).

Environment
    MUSKOS_QEMU             path to qemu-system-x86_64 ("none" skips the test)
    MUSKOS_BOOT_TIMEOUT     seconds per boot (default 180)
    MUSKOS_INSTALL_TIMEOUT  seconds for the unattended install (default 600)
    MUSKOS_INSTALLED_DISK   existing disk; skips step 2

If QEMU is not installed the script prints "QEMU не найден" and exits 0.
Failures save a screenshot and the log tail under out/test/.
"""
import os
import re
import shutil
import socket
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
WORK = os.path.dirname(HERE)
OUT = os.path.join(WORK, 'out')
TEST = os.path.join(OUT, 'test')
VERSION = open(os.path.join(HERE, 'VERSION'), encoding='utf-8').read().strip()
ISO = os.path.join(OUT, 'muskos-%s.iso' % VERSION)
TIMEOUT = int(os.environ.get('MUSKOS_BOOT_TIMEOUT', '180'))
INSTALL_TIMEOUT = int(os.environ.get('MUSKOS_INSTALL_TIMEOUT', '600'))
QEMU = None
QEMU_IMG = None
STAGE = None


def find_qemu():
    p = os.environ.get('MUSKOS_QEMU')
    if p and p.lower() == 'none':
        return None
    if p and os.path.isfile(p):
        return p
    for name in ('qemu-system-x86_64', 'qemu-system-x86_64.exe'):
        for d in os.environ.get('PATH', '').split(os.pathsep):
            cand = os.path.join(d, name)
            if os.path.isfile(cand):
                return cand
    for cand in (r'C:\Program Files\qemu\qemu-system-x86_64.exe',
                 '/usr/bin/qemu-system-x86_64'):
        if os.path.isfile(cand):
            return cand
    return None


def stage(path):
    """QEMU on Windows cannot open non-ASCII paths: hard-link into an ASCII dir."""
    dst = os.path.join(STAGE, os.path.basename(path))
    if os.path.exists(dst):
        return dst
    try:
        os.link(path, dst)
    except OSError:
        shutil.copy2(path, dst)
    return dst


def free_port():
    s = socket.socket()
    s.bind(('127.0.0.1', 0))
    port = s.getsockname()[1]
    s.close()
    return port


def mon_cmd(port, cmd):
    try:
        s = socket.create_connection(('127.0.0.1', port), 3)
        s.settimeout(2)
        s.sendall((cmd + '\n').encode())
        time.sleep(0.4)
        try:
            s.recv(65536)
        except Exception:
            pass
        s.close()
    except Exception:
        pass


def tail(path, lines=40):
    try:
        data = open(path, 'r', encoding='utf-8', errors='replace').read().splitlines()
        return '\n'.join(data[-lines:])
    except Exception:
        return '(no log)'


def copy_to_test(src, name):
    if not src or not os.path.isfile(src):
        return None
    dst = os.path.join(TEST, name)
    shutil.copy2(src, dst)
    return dst


def screenshot(port, name):
    ppm = os.path.join(STAGE, name + '.ppm')
    mon_cmd(port, 'screendump %s' % ppm.replace('\\', '/'))
    end = time.time() + 5
    while time.time() < end and not os.path.isfile(ppm):
        time.sleep(0.2)
    if not os.path.isfile(ppm):
        return None
    try:
        from PIL import Image
        png = os.path.join(STAGE, name + '.png')
        Image.open(ppm).save(png)
        return copy_to_test(png, name + '.png')
    except Exception:
        return copy_to_test(ppm, name + '.ppm')


def wait_for(log, markers, timeout, proc):
    rx = [re.compile(m) for m in markers]
    end = time.time() + timeout
    while time.time() < end:
        if os.path.isfile(log):
            try:
                seen = open(log, 'r', encoding='utf-8', errors='replace').read()
            except Exception:
                seen = ''
            for i, r in enumerate(rx):
                if r.search(seen):
                    return markers[i]
        if proc.poll() is not None:
            break
        time.sleep(0.5)
    return None


def boot(name, args, markers, timeout=None):
    timeout = timeout or TIMEOUT
    log = os.path.join(STAGE, '%s-serial.log' % name)
    errlog = os.path.join(STAGE, '%s-qemu.err' % name)
    if os.path.exists(log):
        os.remove(log)
    port = free_port()
    cmd = [
        QEMU, '-m', '2048', '-smp', '2', '-display', 'none',
        '-serial', 'file:%s' % log.replace('\\', '/'),
        '-monitor', 'tcp:127.0.0.1:%d,server,nowait' % port,
    ] + args
    print('  booting %s...' % name)
    errf = open(errlog, 'w', encoding='utf-8', errors='replace')
    proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=errf)
    try:
        found = wait_for(log, markers, timeout, proc)
        copy_to_test(log, '%s-serial.log' % name)
        if found:
            print('    ok: %s' % found)
            return True
        print('    FAIL: marker not seen in %d s' % timeout)
        copy_to_test(errlog, '%s-qemu.err' % name)
        shot = screenshot(port, '%s-fail' % name)
        if shot:
            print('    screenshot: %s' % shot)
        err_tail = tail(errlog, 10).strip()
        if err_tail:
            print('    qemu stderr:')
            print('\n'.join('      ' + l for l in err_tail.splitlines()))
        print('    log tail:')
        print('\n'.join('      ' + l for l in tail(log).splitlines()))
        return False
    finally:
        try:
            proc.kill()
            proc.wait(timeout=10)
        except Exception:
            pass
        errf.close()


def find_ovmf():
    for code in (r'C:\Program Files\qemu\share\edk2-x86_64-code.fd',
                 '/usr/share/OVMF/OVMF_CODE.fd',
                 '/usr/share/edk2/x64/OVMF_CODE.fd'):
        if os.path.isfile(code):
            for var in (r'C:\Program Files\qemu\share\edk2-i386-vars.fd',
                        '/usr/share/OVMF/OVMF_VARS.fd'):
                if os.path.isfile(var):
                    return code, var
    return None


def uefi_boot(iso):
    ovmf = find_ovmf()
    if not ovmf:
        print('  OVMF не найден — UEFI-загрузка пропущена')
        return True
    code, var = ovmf
    var_copy = os.path.join(STAGE, 'ovmf-vars.fd')
    shutil.copy2(var, var_copy)
    port = free_port()
    log = os.path.join(STAGE, 'uefi-serial.log')
    print('  booting UEFI (OVMF)...')
    proc = subprocess.Popen([
        QEMU, '-m', '2048', '-smp', '2', '-display', 'none',
        '-drive', 'if=pflash,format=raw,readonly=on,file=%s' % code,
        '-drive', 'if=pflash,format=raw,file=%s' % var_copy,
        '-cdrom', iso, '-boot', 'd',
        '-serial', 'file:%s' % log.replace('\\', '/'),
        '-monitor', 'tcp:127.0.0.1:%d,server,nowait' % port,
    ], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        time.sleep(min(TIMEOUT, 120))
        shot = screenshot(port, 'uefi')
        alive = proc.poll() is None
        print('    %s; screenshot: %s' % (
            'running' if alive else 'exited', shot or '(none)'))
        return True
    finally:
        try:
            proc.kill()
            proc.wait(timeout=10)
        except Exception:
            pass


def main():
    global QEMU, QEMU_IMG, STAGE
    os.makedirs(TEST, exist_ok=True)
    QEMU = find_qemu()
    if not QEMU:
        print('QEMU не найден — тест загрузки пропущен')
        return 0
    if not os.path.isfile(ISO):
        print('ISO не найден: %s' % ISO)
        return 1
    QEMU_IMG = os.path.join(os.path.dirname(QEMU), 'qemu-img.exe'
                            if os.name == 'nt' else 'qemu-img')

    drive = os.path.splitdrive(OUT)[0] or 'C:'
    STAGE = os.path.join(drive + os.sep, 'muskos-boot-test-%d' % os.getpid())
    shutil.rmtree(STAGE, ignore_errors=True)
    os.makedirs(STAGE)

    print('MuskOS boot test (QEMU: %s, timeout %d/%d s)' % (
        QEMU, TIMEOUT, INSTALL_TIMEOUT))
    ok = True
    try:
        kern = stage(os.path.join(OUT, 'bzImage'))
        initrd = stage(os.path.join(OUT, 'initramfs.gz'))
        iso = stage(ISO)

        # 1. the real ISO boot path: BIOS El Torito, default menu entry
        ok = boot('live-iso', ['-cdrom', iso, '-boot', 'd'], [
            r'\[muskos\] live desktop image found',
            r'\[session\] starting the MuskOS shell',
        ]) and ok

        # 2. unattended install of the Live edition into a fresh disk
        disk = os.environ.get('MUSKOS_INSTALLED_DISK')
        if disk and os.path.isfile(disk):
            disk = stage(disk)
        else:
            disk = os.path.join(STAGE, 'installed.qcow2')
            subprocess.run([QEMU_IMG, 'create', '-f', 'qcow2', disk, '8G'],
                           check=True, stdout=subprocess.DEVNULL)
            ok = boot('install', [
                '-kernel', kern, '-initrd', initrd,
                '-append', 'muskos.live muskos.install muskos.autotest=live '
                           'quiet loglevel=3 console=tty0 console=ttyS0',
                '-drive', 'file=%s,if=virtio,format=qcow2' % disk,
                '-cdrom', iso,
            ], [r'MuskOS is installed', r'AUTOTEST_INSTALL_RC=0'],
                timeout=INSTALL_TIMEOUT) and ok

        # 3. boot the installed system
        ok = boot('installed', [
            '-kernel', kern, '-initrd', initrd,
            '-append', 'root=/dev/vda2 rw quiet loglevel=3 console=tty0 console=ttyS0',
            '-drive', 'file=%s,if=virtio,format=qcow2,snapshot=on' % disk,
        ], [
            r'\[session\] starting the MuskOS shell',
            r'\[session\] X11 is not installed',
            r'legacy desktop',
        ]) and ok

        # 4. UEFI smoke boot (visual; screenshot only)
        uefi_boot(iso)
    finally:
        shutil.rmtree(STAGE, ignore_errors=True)

    print('boot test:', 'PASS' if ok else 'FAIL')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
