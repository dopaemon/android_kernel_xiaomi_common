#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0
# Write display-only text for the installer using the Image in the zip.
set -euo pipefail

: "${KERNEL_SRC:?}" "${KERNEL_SERIES:?}" "${DEVICE:?}"
source_sha=$(git -C "$KERNEL_SRC" rev-parse --verify HEAD)
python3 - "${1:?missing AnyKernel3 directory}" "$source_sha" <<'PY'
import gzip
import os
from pathlib import Path
import re
import sys
import zlib

ak3, sha = Path(sys.argv[1]), sys.argv[2]
src = Path(os.environ['KERNEL_SRC'])
series, device = os.environ['KERNEL_SERIES'], os.environ['DEVICE']
if series not in ('5.10', '6.6') or not re.fullmatch(r'[a-z0-9_-]+', device):
    sys.exit('Invalid kernel series or device')

image = (ak3 / 'boot-files/Image').read_bytes()
release = re.search(rb'Linux version ([a-zA-Z0-9._+-]+) ', image)
if not release or not release[1].decode().startswith(series + '.'):
    sys.exit(f'Expected a Linux {series}.x Image')
version = release[1].decode()

# IKCONFIG is authoritative for this Image, including Kleaf config fragments.
config = ''
embedded = re.search(rb'IKCFG_ST(\x1f\x8b\x08.*?)IKCFG_ED', image, re.S)
if embedded:
    try:
        config = gzip.decompress(embedded[1]).decode()
    except (OSError, EOFError, UnicodeError, zlib.error):
        pass
del image

if not config:
    for name in ('KOUT', 'DIST'):
        if os.environ.get(name):
            path = Path(os.environ[name]) / '.config'
            if path.is_file():
                config = path.read_text()
                break

resolved = bool(config)
if not resolved:
    path = src / 'arch/arm64/configs/gki_defconfig'
    if path.is_file():
        config = path.read_text()

def feature(symbol, version=''):
    if re.search(r'^CONFIG_' + symbol + r'=y$', config, re.M):
        if not resolved:
            return 'configured only'
        return version or 'enabled'
    if re.search(r'^CONFIG_' + symbol + r'=m$', config, re.M):
        return 'module configured'
    if resolved or re.search(r'^# CONFIG_' + symbol + r' is not set$', config, re.M):
        return 'disabled' if resolved else 'configured off'
    return 'unknown'

def header_version(header, macro):
    path = src / 'include/linux' / header
    if path.is_file():
        match = re.search(r'^#define\s+' + macro + r'\s+"([a-zA-Z0-9._+-]+)"',
                          path.read_text(), re.M)
        if match:
            return match[1]
    return ''

build = 'kleaf' if series == '6.6' else 'kbuild'
log = Path(os.environ.get('GITHUB_WORKSPACE', '.')) / f'build-{device}-{build}.log'
ksu = ''
if log.is_file():
    for line in log.open(errors='replace'):
        match = re.search(r'-- KernelSU(?:-Next)? version: ([0-9]+)\b', line)
        if match:
            ksu = match[1]

result = [
    f'DoraCore {version}',
    f'Device {device}',
    f'Source {sha}',
    'KernelSU ' + feature('KSU', ksu),
    'SUSFS ' + feature('KSU_SUSFS', header_version('susfs.h', 'SUSFS_VERSION')),
    'BORE ' + feature('SCHED_BORE', header_version('sched/bore.h', 'SCHED_BORE_VERSION')),
]
dest = ak3 / 'doracore-info.txt'
dest.write_text('\n'.join(result) + '\n')
dest.chmod(0o644)
print(dest.read_text(), end='')
PY
