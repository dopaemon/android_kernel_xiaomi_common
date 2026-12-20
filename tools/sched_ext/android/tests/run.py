#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the controllers of a signed DoraCore APK inside a disposable ARM64 guest."""
import argparse
import gzip
import hashlib
import io
import os
from pathlib import Path
import shutil
import stat
import subprocess
import tempfile
import zipfile

HERE = Path(__file__).resolve().parent
APP = 'data/app/test'
EXEC = stat.S_IFREG | 0o755
LINK = stat.S_IFLNK | 0o777
SECTIONS = ('cpu', 'gpu', 'battery', 'system', 'info', 'display')


def boot_files(payload, toolkit):
    names = ('module.prop', 'service.sh', 'post-fs-data.sh', 'dc.sh', 'action.sh', 'skip_mount')
    with zipfile.ZipFile(io.BytesIO(payload)) as boot_zip:
        corrupt = boot_zip.testzip()
        if corrupt:
            raise SystemExit(f'Corrupt Boot ZIP entry: {corrupt}')
        for name in names:
            if boot_zip.namelist().count(name) != 1:
                raise SystemExit(f'Expected a single Boot ZIP entry for {name}')
            content = boot_zip.read(name)
            if name == 'module.prop' and b'id=doracore_toolkit_boot' not in content.splitlines():
                raise SystemExit('Unexpected Boot module ID')
            if name == 'dc.sh' and content != toolkit:
                raise SystemExit('Boot dc.sh and APK toolkit.sh differ')
            if name.endswith('.sh') and not (boot_zip.getinfo(name).external_attr >> 16) & 0o111:
                raise SystemExit(f'Boot script is not executable: {name}')
            if name.endswith('.sh') and not content.strip():
                raise SystemExit(f'Empty Boot script: {name}')
            yield name, content


def make_initrd(args, work):
    """Create a newc archive without requiring cpio or root on the host."""
    data = bytearray()

    def add(name, mode, content=b'', major=0, minor=0):
        filename = name.encode() + b'\0'
        fields = (len(data) + 1, mode, 0, 0, 2 if stat.S_ISDIR(mode) else 1,
                  0, len(content), 0, 0, major, minor, len(filename), 0)
        data.extend(b'070701' + ''.join(f'{i:08x}' for i in fields).encode())
        for block in (filename, content):
            data.extend(block)
            data.extend(b'\0' * (-len(data) % 4))

    def add_helper(name):
        output = work.with_name(name)
        subprocess.run([args.cc, '-O2', '-static', '-Wall', '-Wextra', '-Werror',
                        HERE / (name + '.c'), '-o', output], check=True)
        add(name, EXEC, output.read_bytes())

    for name in ('dev', 'proc', 'sys', 'tmp', 'bin', 'system', 'system/bin',
                 'data', 'data/app', APP):
        add(name, stat.S_IFDIR | 0o755)
    add('dev/console', stat.S_IFCHR | 0o600, major=5, minor=1)
    add('bin/busybox', EXEC, args.busybox.read_bytes())
    add('bin/sh', LINK, b'/bin/busybox')
    add('system/bin/sh', LINK, b'/bin/busybox')
    if args.ufs:
        add('qa-ufs', EXEC, (HERE / 'qa-ufs').read_bytes())
    add('qa-init', EXEC, (HERE / 'qa-init').read_bytes())
    add('work', EXEC, work.read_bytes())
    with zipfile.ZipFile(args.apk) as apk:
        def asset(name):
            if apk.namelist().count(name) != 1:
                raise SystemExit(f'Expected a single APK entry for {name}')
            return apk.read(name)

        scheduler = asset('lib/arm64-v8a/libscx_simple.so')
        add(f'{APP}/libscx_simple.so', EXEC, scheduler)
        # An independent copy tests that the app cannot replace a foreign scheduler.
        add('scx_simple', EXEC, scheduler)
        add(f'{APP}/root.sh', EXEC, asset('assets/root.sh'))
        if not args.scx_only:
            add_helper('qa-netdev')
            add('qa-network', EXEC, (HERE / 'qa-network').read_bytes())
            add('qa-power', EXEC, (HERE / 'qa-power').read_bytes())
            add('qa-block', EXEC, (HERE / 'qa-block').read_bytes())
            add('qa-walt', EXEC, (HERE / 'qa-walt').read_bytes())
            if args.f2fs_image:
                add_helper('qa-f2fs-dm')
                add('qa-f2fs', EXEC, (HERE / 'qa-f2fs').read_bytes())
                add('mnt', stat.S_IFDIR | 0o755)
                # The guest gets a private copy. QEMU never attaches a host drive.
                add('scratch.img', stat.S_IFREG | 0o600, args.f2fs_image.read_bytes())
            registry = asset('assets/controls.tsv')
            if b'DC_REGISTRY' in registry:
                raise ValueError('reserved registry delimiter')
            script = (b"registry() { cat <<'DC_REGISTRY'\n" + registry
                      + b"\nDC_REGISTRY\n}\n" + asset('assets/explorer.sh'))
            add(f'{APP}/explorer.sh', EXEC, script)
            toolkit = asset('assets/toolkit.sh')
            add(f'{APP}/toolkit.sh', EXEC, toolkit)
            add('qa-boot', stat.S_IFDIR | 0o755)
            for name, content in boot_files(asset('assets/DoraCore-Toolkit-Boot.zip'), toolkit):
                mode = EXEC if name.endswith('.sh') else stat.S_IFREG | 0o644
                add(f'qa-boot/{name}', mode, content)
            add('android-stub', EXEC, (HERE / 'android-stub').read_bytes())
            for name in ('getprop', 'getenforce', 'dumpsys', 'settings', 'resetprop', 'setprop'):
                add(f'system/bin/{name}', LINK, b'/android-stub')
    add('TRAILER!!!', 0)
    data.extend(b'\0' * (-len(data) % 512))
    return gzip.compress(data, compresslevel=1, mtime=0)


def boot(args, initrd):
    command = [
        'qemu-system-aarch64', '-M', 'virt,gic-version=3,highmem=off',
        '-accel', args.accel, '-cpu', 'host' if args.accel == 'hvf' else 'max', '-m', '2048', '-smp', str(args.cpus),
        '-nic', 'none', '-display', 'none', '-serial', 'stdio', '-monitor', 'none',
        '-no-reboot', '-kernel', args.image, '-initrd', initrd, '-append',
        'console=ttyAMA0,115200 earlycon=pl011,0x09000000 rdinit=/qa-init loglevel=7 panic=2',
    ]
    if args.isolate_cpu1:
        command[-1] += ' isolcpus=1'
    if args.ufs:
        # Disposable virtual LUs only. No path to host media or backing file.
        command.extend(['-device', 'ufs,id=ufs0,serial=DoraCoreTest'])
        for lun in range(2):
            command.extend(['-blockdev', f'driver=null-co,node-name=lu{lun},size=268435456',
                            '-device', f'ufs-lu,bus=ufs0,lun={lun},drive=lu{lun}'])
    print('Guest log:', args.log, flush=True)
    try:
        with args.log.open('wb') as log:
            process = subprocess.run(command, stdin=subprocess.DEVNULL, stdout=log,
                                     stderr=subprocess.STDOUT, timeout=args.timeout)
    except subprocess.TimeoutExpired:
        raise SystemExit(f'QEMU timed out after {args.timeout}s. See {args.log}')
    result = args.log.read_text(errors='replace')
    print(result[result.find('QA_BEGIN'):] if 'QA_BEGIN' in result else result[-2500:])
    failures = ('QA_FAIL', 'WARNING: CPU', 'Kernel panic', 'BUG: ', 'Oops:',
                'CFI failure', 'errored, disabling')
    expected = ['QA_BORE_DEFAULT_PASS', 'QA_MODE_PASS vtime', 'QA_MODE_PASS partial',
                'QA_MODE_PASS fifo', 'QA_SWITCH_PASS', 'QA_FOREIGN_PASS', 'QA_ALL_PASS']
    if not args.scx_only:
        if args.isolate_cpu1:
            expected.append('QA_RPS_ISOLATION_PASS')
        if args.ufs:
            expected.append('QA_UFS_PASS')
        if args.f2fs_image:
            expected.append('QA_F2FS_PASS')
        expected.extend(('QA_BOOST_STALE_PASS', 'QA_GAME_AFFINITY_PASS', 'QA_GAME_FIXTURE_PASS', 'QA_CONF_VERIFY_PASS', 'QA_NET_CONF_PASS', 'QA_DELAY_DRIVERS_PASS', 'QA_DELAY_FIXTURES_PASS', 'QA_POWER_PASS', 'QA_POWER_FIXTURE_PASS', 'QA_BLOCK_PASS', 'QA_NETWORK_PASS', 'QA_WALT_FIXTURE_PASS', 'QA_BQL_PASS', 'QA_VECTOR_PASS', 'QA_SLAB_PASS', 'QA_EXPLORER_PASS', 'QA_SYNTHETIC_NODES_PASS', 'QA_TOOLKIT_WRITES_PASS',
                         'QA_WRITEBACK_PASS', 'QA_ZRAM_FIXTURE_PASS',
                         'QA_MODULE_STATE_PASS', 'QA_BOOT_COMPANION_PASS'))
        expected.extend('QA_DUMP_PASS ' + section for section in SECTIONS)
    if (process.returncode or any(item not in result for item in expected)
            or any(item in result for item in failures)):
        raise SystemExit(f'QA failed. See {args.log}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('apk', type=Path)
    parser.add_argument('--image', required=True, type=Path, help='DoraCore ARM64 Image')
    parser.add_argument('--busybox', required=True, type=Path, help='static ARM64 BusyBox')
    parser.add_argument('--cc', default='aarch64-linux-gnu-gcc', help='ARM64 compiler')
    parser.add_argument('--apksigner', default=shutil.which('apksigner'))
    parser.add_argument('--accel', choices=['tcg', 'hvf'], default='tcg',
                        help='use hvf on an ARM64 Mac or tcg for portable emulation')
    parser.add_argument('--cpus', type=int, default=2)
    parser.add_argument('--timeout', type=int, default=1700)
    parser.add_argument('--log', type=Path, default=Path('doracore-qemu.log'))
    parser.add_argument('--scx-only', action='store_true', help='skip Toolkit tests')
    parser.add_argument('--ufs', action='store_true', help='exercise two simulated UFS disks')
    parser.add_argument('--f2fs-image', type=Path, metavar='FILE',
                        help='copy a fresh F2FS scratch image with compression into the guest')
    parser.add_argument('--isolate-cpu1', action='store_true',
                        help='boot with isolcpus=1 and verify RPS excludes that CPU')
    args = parser.parse_args()
    if args.isolate_cpu1 and (args.scx_only or args.cpus < 2):
        parser.error('--isolate-cpu1 requires the Toolkit tests and at least two CPUs')
    if args.ufs and args.scx_only:
        parser.error('--ufs requires the Toolkit tests')
    if args.f2fs_image:
        if args.scx_only:
            parser.error('--f2fs-image requires the Toolkit tests')
        if args.f2fs_image.is_symlink() or not args.f2fs_image.is_file():
            parser.error('--f2fs-image requires a regular scratch file')
        if args.f2fs_image.stat().st_size > 256 * 1024 * 1024:
            parser.error('--f2fs-image must fit in 256 MiB of guest RAM')
        with args.f2fs_image.open('rb') as scratch:
            scratch.seek(1024)
            if scratch.read(4) != bytes.fromhex('10 20 f5 f2'):
                parser.error('--f2fs-image lacks an F2FS superblock')
        if args.log.exists() and args.log.samefile(args.f2fs_image):
            parser.error('--log must be separate from --f2fs-image')
    if not args.apksigner:
        sdk = os.getenv('ANDROID_HOME') or os.getenv('ANDROID_SDK_ROOT')
        if sdk:
            args.apksigner = next(reversed(sorted(Path(sdk).glob('build-tools/*/apksigner'))), None)
        if not args.apksigner:
            parser.error('Pass --apksigner or set ANDROID_HOME to the Android SDK')
    for tool in (args.cc, args.apksigner, 'qemu-system-aarch64'):
        if not shutil.which(tool):
            parser.error(f'Missing executable: {tool}')
    subprocess.run([args.apksigner, 'verify', '--print-certs', args.apk], check=True)
    print('APK SHA256:', hashlib.sha256(args.apk.read_bytes()).hexdigest(), flush=True)
    with tempfile.TemporaryDirectory(prefix='doracore-qa-') as tmp:
        work = Path(tmp) / 'work'
        initrd = Path(tmp) / 'qa.cpio.gz'
        subprocess.run([args.cc, '-O2', '-static', HERE / 'work.c', '-o', work], check=True)
        initrd.write_bytes(make_initrd(args, work))
        boot(args, initrd)


if __name__ == '__main__':
    main()
