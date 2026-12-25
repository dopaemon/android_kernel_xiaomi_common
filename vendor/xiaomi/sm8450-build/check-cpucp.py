#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise CPUCP probe with a pending doorbell on QEMU's ARM64 virt board."""

import argparse
from contextlib import ExitStack
import gzip
import os
import re
from pathlib import Path
import selectors
import socket
import subprocess
import sys
import tempfile
import time

# MMIO is backed by reserved guest RAM. SPI 62 is the CPUCP line on Ukee.
TX = 0x9e100000
RX = 0x9e110000
SPI = 62
GICD = 0x08000000
MACHINE = 'virt,gic-version=3,highmem=off'

INIT = b"""#!/bin/sh
export PATH=/bin
/bin/busybox --install -s /bin
set -eu
trap 'echo CPUCP_FAIL; poweroff -f' EXIT
mount -t proc proc /proc
mount -t sysfs sysfs /sys
mount -t devtmpfs devtmpfs /dev
echo CPUCP_LOAD
read -r reply
insmod /qcom_cpucp.ko
test -L /sys/bus/platform/devices/9e100000.cpucp-test/driver
echo CPUCP_BOUND
read -r reply
grep qcom_cpucp /proc/interrupts
rmmod qcom_cpucp
echo CPUCP_DONE
trap - EXIT
poweroff -f
"""


def ramdisk(dist, busybox):
    root = Path('initrd')
    root.mkdir()
    for name in ('bin', 'dev', 'proc', 'sys'):
        (root / name).mkdir()
    for name, content in [('bin/busybox', busybox.read_bytes()), ('init', INIT)]:
        (root / name).write_bytes(content)
        (root / name).chmod(0o755)
    (root / 'bin/sh').symlink_to('busybox')
    (root / 'qcom_cpucp.ko').write_bytes((dist / 'qcom_cpucp.ko').read_bytes())
    paths = ''.join(f'{p.relative_to(root)}\n' for p in sorted(root.rglob('*')))
    data = subprocess.check_output(['cpio', '-o', '-H', 'newc'], cwd=root,
                                   input=paths.encode())
    Path('initrd.gz').write_bytes(gzip.compress(data, compresslevel=1))


def board(qemu):
    subprocess.run(qemu + ['-machine', MACHINE + ',dumpdtb=virt.dtb'], check=True)

    def put(node, prop, *values, kind='x'):
        subprocess.run(['fdtput', '-p', '-t', kind, 'virt.dtb', node, prop,
                        *[str(v) for v in values]], check=True)

    put('/reserved-memory', '#address-cells', 2)
    put('/reserved-memory', '#size-cells', 2)
    put('/reserved-memory', 'ranges')
    region = f'/reserved-memory/test@{TX:x}'
    put(region, 'reg', 0, hex(TX), 0, '12000')
    put(region, 'no-map')
    dev = f'/cpucp-test@{TX:x}'
    put(dev, 'compatible', 'qcom,cpucp', kind='s')
    put(dev, 'reg', 0, hex(TX), 0, '10', 0, hex(RX), 0, '2000')
    put(dev, 'reg-names', 'tx', 'rx', kind='s')
    put(dev, '#mbox-cells', 1)
    put(dev, 'interrupts', 0, hex(SPI), 4)


def command(stream, op, address, value=None):
    text = f'{op} {address:#x}'
    if value is not None:
        text += f' {value:#x}'
    stream.write((text + '\n').encode())
    reply = stream.readline().split()
    if not reply or reply[0] != b'OK':
        raise RuntimeError(f'QEMU qtest failed: {text} -> {reply}')
    if len(reply) > 1:
        return int(reply[1], 0)


def signal(stream, channel):
    command(stream, 'writel', RX + channel * 4096 + 0x30c, 8)
    # Interrupt IDs 0..31 are private. Set the SPI pending in GICD_ISPENDR.
    irq = SPI + 32
    command(stream, 'writel', GICD + 0x200 + (irq // 32) * 4, 1 << (irq % 32))


def check_clear(stream, channel):
    # QEMU's RAM does not implement the doorbell clear side effect.
    deadline = time.monotonic() + 2
    while command(stream, 'readl', RX + channel * 4096 + 0x308) != 8:
        if time.monotonic() >= deadline:
            raise RuntimeError(f'no ACK on channel {channel}')
        time.sleep(0.01)
    command(stream, 'writel', RX + channel * 4096 + 0x30c, 0)


def exercise(vm, pending):
    data = bytearray()
    sent = bound = False
    deadline = time.monotonic() + 75
    with ExitStack() as stack:
        sock = stack.enter_context(socket.socket(socket.AF_UNIX))
        poll = stack.enter_context(selectors.DefaultSelector())
        sock.settimeout(3)
        poll.register(vm.stdout, selectors.EVENT_READ)
        while time.monotonic() < deadline:
            if not poll.select(1):
                continue
            block = os.read(vm.stdout.fileno(), 16384)
            if not block:
                break
            sys.stdout.buffer.write(block)
            sys.stdout.buffer.flush()
            data.extend(block)
            if any(s in data for s in (b'Kernel panic', b'CPUCP_FAIL', b'WARNING: CPU',
                                       b'Oops: Fatal exception', b'BUG:')):
                raise RuntimeError('guest failed')
            if not sent and b'CPUCP_LOAD' in data:
                sock.connect('qtest.sock')
                stream = stack.enter_context(sock.makefile('rwb', buffering=0))
                if pending:
                    signal(stream, 0)
                vm.stdin.write(b'go\n')
                sent = True
            if sent and not bound and b'CPUCP_BOUND' in data:
                if pending:
                    check_clear(stream, 0)
                signal(stream, 1)
                check_clear(stream, 1)
                vm.stdin.write(b'go\n')
                bound = True
            if bound and b'CPUCP_DONE' in data:
                line = re.search(rb'(?m)^\s*\d+:\s+(\d+)\s+[^\r\n]*\bqcom_cpucp\b', data)
                if not line or int(line[1]) != (2 if pending else 1):
                    raise RuntimeError('unexpected CPUCP interrupt count')
                print('\nPASS CPUCP', 'pending IRQ' if pending else 'quiet probe', flush=True)
                return
    raise RuntimeError('missing CPUCP completion')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('dist', type=Path, help='Kleaf output containing Image and qcom_cpucp.ko')
    parser.add_argument('busybox', type=Path, help='statically linked ARM64 BusyBox with insmod and rmmod')
    args = parser.parse_args()
    dist = args.dist.resolve()
    busybox = args.busybox.resolve()
    # Run probe and IRQ on the same vCPU to exercise the registration window.
    qemu = ['qemu-system-aarch64', '-accel', 'tcg,thread=single', '-cpu', 'max',
            '-smp', '1', '-m', '2048', '-nic', 'none', '-display', 'none',
            '-monitor', 'none', '-no-reboot']
    here = Path.cwd()
    with tempfile.TemporaryDirectory(prefix='cpucp-') as tmp:
        try:
            os.chdir(tmp)
            ramdisk(dist, busybox)
            board(qemu)
            cmd = qemu + ['-machine', MACHINE, '-serial', 'stdio', '-dtb', 'virt.dtb',
                          '-kernel', str(dist / 'Image'), '-initrd', 'initrd.gz',
                          '-append', 'console=ttyAMA0,115200 loglevel=6 rdinit=/init '
                          'panic=1 irqaffinity=0 random.trust_cpu=on kunit.enable=0',
                          '-qtest', 'unix:qtest.sock,server=on,wait=off',
                          '-qtest-log', os.devnull]
            for pending in (False, True):
                with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                      stderr=subprocess.STDOUT, bufsize=0) as vm:
                    try:
                        exercise(vm, pending)
                    finally:
                        vm.terminate()
                        try:
                            vm.wait(timeout=5)
                        except subprocess.TimeoutExpired:
                            vm.kill()
        finally:
            os.chdir(here)


if __name__ == '__main__':
    try:
        main()
    except (OSError, RuntimeError, subprocess.CalledProcessError) as error:
        sys.exit(f'CPUCP test failed: {error}')
