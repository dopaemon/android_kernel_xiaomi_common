#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check a Mayfly or Marble distribution for a matching kernel and modules."""
import argparse
from pathlib import Path
import re
import struct
import sys
import zlib


def names(path):
    """Accept directory-qualified .ko paths, blank lines and comments."""
    entries = (line.partition('#')[0].strip() for line in path.read_text().splitlines())
    return {Path(name).name for name in entries if name}


def image_config(image):
    data = image.read_bytes()
    if data[56:60] != b'ARMd':
        raise ValueError(f'{image} is not an uncompressed ARM64 Image')
    release = set(re.findall(rb'Linux version ([0-9][^ \0\n]+) ', data))
    if len(release) != 1:
        raise ValueError('Cannot identify a unique kernel release')
    start = data.index(b'IKCFG_ST\x1f\x8b') + 8
    config = zlib.decompress(data[start:], 31).decode()
    return release.pop().decode(), config


def module_sections(path):
    """Read just the metadata and modversion sections from an ARM64 module."""
    with path.open('rb') as stream:
        header = stream.read(64)
        if (header[:6] != b'\x7fELF\x02\x01' or
                struct.unpack_from('<HH', header, 16) != (1, 183)):
            raise ValueError(f'{path} is not a little-endian AArch64 ELF object')
        offset = struct.unpack_from('<Q', header, 40)[0]
        size, count, index = struct.unpack_from('<HHH', header, 58)
        if size != 64 or not 0 < index < count:
            raise ValueError(f'{path} has an invalid ELF section table')
        stream.seek(offset)
        table = stream.read(size * count)

        def read(i):
            pos, length = struct.unpack_from('<QQ', table, i * size + 24)
            if pos + length > path.stat().st_size:
                raise ValueError(f'{path} has an invalid section length')
            stream.seek(pos)
            return stream.read(length)

        strings = read(index)
        sections = {}
        crc_tables = {}
        for i in range(count):
            pos = struct.unpack_from('<I', table, i * size)[0]
            key = strings[pos:strings.index(b'\0', pos)]
            if key in (b'.modinfo', b'__versions', b'.symtab', b'.strtab'):
                sections[key] = read(i)
            if key.startswith(b'__kcrctab'):
                crc_tables[i] = read(i)

        # External modules can export symbols absent from the kernel's
        # Module.symvers. Read their CRCs directly from the ELF sections.
        symbols = sections.pop(b'.symtab')
        names_blob = sections.pop(b'.strtab')
        exports = {}
        for name, index, offset in struct.iter_unpack('<I2xHQ8x', symbols):
            if index not in crc_tables or not names_blob.startswith(b'__crc_', name):
                continue
            symbol = names_blob[name + 6:names_blob.index(b'\0', name)].decode()
            exports[symbol] = struct.unpack_from('<I', crc_tables[index], offset)[0]
        sections[b'exports'] = exports
        return sections


def check_config(config):
    enabled = set(config.splitlines())
    required = """
        ARCH_WAIPIO ARCH_CAPE ARM64_4K_PAGES CPUSETS SCHED_CLASS_EXT SCHED_HMBIRD
        SCHED_HMBIRD_DEFAULT_ON SCHED_POC_SELECTOR CPU_IDLE_GOV_NAP FUTEX
        SCHED_BORE SCHED_HRTICK SCHED_THERMAL_APPS CPU_FREQ_LIMIT_STATS CPU_FREQ_GOV_SCHEDUTIL
        OPLUS_FEATURE_SCHED_ASSIST OPLUS_FEATURE_GAME_OPT QCOM_PANEL_EVENT_NOTIFIER=m
        QCOM_CPUCP=m QCOM_SOCINFO=m QCOM_LLCC=m INTERCONNECT_QCOM_WAIPIO=m
        QCOM_DMABUF_HEAPS=m QCOM_DMABUF_HEAPS_SYSTEM_UNCACHED
        SCHED_WALT=m ARM_QCOM_CPUFREQ_HW=m OPLUS_BINDER_STRATEGY XIAOMI_BINDER_PRIO
        OPLUS_FEATURE_ZRAM_OPT OPLUS_SYNC_FENCE OPLUS_FEATURE_HANS_FREEZE
        MI_THERMAL_INTERFACE=m HAVE_CHARGE_TEMP PSI LRU_GEN LRU_GEN_ENABLED LRU_CAST UKSM
        DAMON DAMON_VADDR DAMON_PADDR DAMON_SYSFS DAMON_RECLAIM DAMON_LRU_SORT
        DAMON_STAT ZRAM=m ZRAM_DEF_COMP_LZ4 ZRAM_WRITEBACK ZRAM_MULTI_COMP
        ZRAM_PACKED_WRITEBACK ZRAM_AUTO_SIZE CRYPTO_LZ4HC F2FS_FS F2FS_FS_COMPRESSION
        EROFS_FS EROFS_FS_ZIP EROFS_FS_ZIP_LZMA EROFS_FS_ZIP_DEFLATE
        EROFS_FS_ZIP_ZSTD EROFS_FS_PAGE_CACHE_SHARE EROFS_FS_BACKED_BY_FILE
        SPADFS_FS=m IPVLAN IPVTAP MACVTAP TCP_CONG_BBR3 MQ_IOSCHED_ADIOS
        ANDROID_MODULE_BLACKLIST MODVERSIONS DEBUG_INFO_BTF CFI_CLANG SECURITY_SELINUX
    """.split()
    expected = {'CONFIG_' + key + ('' if '=' in key else '=y') for key in required}
    missing = sorted(expected - enabled)
    if missing:
        raise ValueError('Missing settings: ' + ', '.join(missing))
    cmdline = re.search(r'^CONFIG_CMDLINE="(.*)"$', config, re.M)
    if not cmdline or 'damon_reclaim.enabled=1' not in cmdline[1].split():
        raise ValueError('Missing boot-time DAMON reclaim')
    print(f'{len(required)} config settings and DAMON boot option present')


def check_modules(modules, symvers, release):
    exports = {}
    for line in symvers.read_text().splitlines():
        crc, name, *_ = line.split()
        exports[name] = int(crc, 16)
    if 'module_layout' not in exports:
        raise ValueError(f'{symvers} lacks module_layout')
    links = {
        'sched-walt.ko': {'hmbird_cpu_util', 'cpufreq_stats_record_boost',
                          'thermal_apps_enabled', 'thermal_apps_boost_util'},
        'panel_event_notifier.ko': {'hmbird_panel_refresh'},
    }
    missing = links.keys() - modules.keys()
    if missing:
        raise ValueError('Missing HMBIRD partners: ' + ', '.join(sorted(missing)))

    requirements = {}
    providers = {}
    dependencies = {}
    identities = {}
    for name, path in modules.items():
        sections = module_sections(path)
        modinfo = sections[b'.modinfo'].split(b'\0')
        magic = [s for s in modinfo if s.startswith(b'vermagic=')]
        if len(magic) != 1 or not magic[0].startswith(b'vermagic=' + release.encode() + b' '):
            raise ValueError(f'{name} has the wrong kernel release')
        fields = dict(item.split(b'=', 1) for item in modinfo if b'=' in item)
        identity = fields[b'name'].decode()
        if identity != path.stem.replace('-', '_') or identity in identities:
            raise ValueError(f'Inconsistent module name {identity} in {name}')
        identities[identity] = name
        dependencies[name] = {d.replace('-', '_') for d in
                              fields.get(b'depends', b'').decode().split(',') if d}
        for symbol, crc in sections[b'exports'].items():
            if symbol in providers:
                raise ValueError(f'{name} and {providers[symbol]} both export {symbol}')
            providers[symbol] = name
            if symbol in exports and exports[symbol] != crc:
                raise ValueError(f'{name} exports a mismatched CRC for {symbol}')
            exports[symbol] = crc
        imports = {}
        for crc, symbol in struct.iter_unpack('<Q56s', sections[b'__versions']):
            imports[symbol.split(b'\0', 1)[0].decode()] = crc
        requirements[name] = imports

    checked = 0
    for name, imports in requirements.items():
        absent = dependencies[name] - identities.keys()
        if absent:
            raise ValueError(f'{name} requires ' + ', '.join(sorted(absent)))
        for symbol in links.get(name, set()) | {'module_layout'}:
            if symbol not in imports:
                raise ValueError(f'{name} missing versioned link to {symbol}')
        for symbol, crc in imports.items():
            if symbol not in exports:
                raise ValueError(f'{name} needs an unlisted symbol {symbol}')
            if exports[symbol] != crc:
                raise ValueError(f'{name} mismatched CRC for {symbol}')
            checked += 1
    print(f'{len(modules)} ARM64 modules match {release}, {checked} symbol CRCs checked')
    return {name: {identities[d] for d in deps} for name, deps in dependencies.items()}


def root_properties(path):
    """Read only the root properties of a dtc-generated flattened tree."""
    data = path.read_bytes()
    magic, size, pos, strings = struct.unpack_from('>4I', data)
    if (magic != 0xd00dfeed or not 40 <= pos < strings < size <= len(data)
            or struct.unpack_from('>II', data, pos) != (1, 0)):
        raise ValueError(f'Invalid flattened device tree {path.name}')
    pos += 8
    properties = {}
    while pos + 4 <= strings:
        token, = struct.unpack_from('>I', data, pos)
        pos += 4
        if token in (1, 2):  # First child or end of root
            return properties
        if token == 4:  # FDT_NOP
            continue
        if token != 3:
            break
        length, offset = struct.unpack_from('>II', data, pos)
        pos += 8
        if pos + length > strings:
            break
        start = strings + offset
        key = data[start:data.index(b'\0', start, size)].decode()
        properties[key] = data[pos:pos + length]
        pos += (length + 3) & ~3
    raise ValueError(f'Invalid root node in {path.name}')


def check_charger(config, module, device):
    """The two GLINK layouts share a module name and vermagic."""
    marble = device == 'marble'
    settings = set(config.splitlines())
    for key in ('MI_CHARGER_M81', 'MI_WIRELESS'):
        expected = f'# CONFIG_{key} is not set' if marble else f'CONFIG_{key}=y'
        if expected not in settings:
            raise ValueError(f'{device} requires {expected}')
    exports = module_sections(module)[b'exports']
    # The original Xiaomi property layout also provides board temperature
    # notifications. An M81 module does not export these entry points.
    for symbol in ('charger_reg_notifier', 'charger_unreg_notifier'):
        if (symbol in exports) != marble:
            raise ValueError(f'{module.name} has the wrong charger ABI for {device}')
    print(f'Charger config and module match {device}')


def check_dist(dist, lists, device='mayfly'):
    if device == 'marble':
        soc, model, board_id = 'ukee', 'sm7475', 0xf
    else:
        soc, model, board_id = 'cape', 'sm8475', 0xc
    base_name = f'{soc}.dtb'
    overlay_name = f'{device}-{model}-pm8008-overlay.dtbo'
    for name in ('Image', 'Module.symvers', base_name, overlay_name):
        if not (dist / name).is_file() or not (dist / name).stat().st_size:
            raise ValueError(f'Missing {name}')
    release, config = image_config(dist / 'Image')
    check_config(config)
    if (dist / '.config').exists() and (dist / '.config').read_text() != config:
        raise ValueError('Distribution .config differs from the embedded config')
    base = root_properties(dist / base_name)
    board = root_properties(dist / overlay_name)
    for tree in (base, board):
        if f'qcom,{soc}'.encode() not in tree['compatible'].split(b'\0'):
            raise ValueError(f'Device trees must target {soc}')
        if device == 'marble' and tree.get('qcom,msm-id') != struct.pack('>II', 591, 0x10000):
            raise ValueError('Wrong SM7475 ID for Marble')
    if board.get('xiaomi,miboard-id') != struct.pack('>II', board_id, 0):
        raise ValueError(f'Wrong Xiaomi board ID for {device}')
    print(f'{soc} base and {device} board ID present')
    check_charger(config, dist / 'qti_battery_charger_main.ko', device)
    modules = {p.name: p for p in dist.glob('*.ko')}
    system = names(dist / 'gki_system_dlkm_modules_arm64')
    if ((dist / 'system_dlkm.modules.load').read_bytes() !=
            (dist / 'gki_system_dlkm_modules_arm64').read_bytes()):
        raise ValueError('LineageOS and standalone system module lists differ')
    if 'zram.ko' not in system or 'spadfs.ko' not in modules:
        raise ValueError('Missing zram in system_dlkm or SPADFS in the module set')
    isolated = {'system_dlkm': system}
    for filename in ('modules.load', 'modules.load.vendor_boot', 'modules.load.recovery'):
        required = names(lists / filename)
        if not required:
            raise ValueError(f'Empty list {filename}')
        absent = sorted(required - modules.keys())
        if absent:
            raise ValueError(f'{filename} missing ' + ', '.join(absent))
        if filename == 'modules.load' and required & system:
            raise ValueError('Vendor load list contains system modules: ' +
                             ', '.join(sorted(required & system)))
        if filename != 'modules.load':
            isolated[filename] = required
        print(f'{filename} contains {len(required)} matching modules')
    if system - modules.keys():
        raise ValueError('Missing system modules: ' + ', '.join(sorted(system - modules.keys())))
    print(f'{len(system)} matching system modules')
    deps = check_modules(modules, dist / 'Module.symvers', release)
    # vendor_dlkm contains all non-system modules. Its load list covers
    # only the ones requested explicitly. The other lists stand alone.
    for stage, files in isolated.items():
        for name in sorted(files):
            missing = deps[name] - files
            if missing:
                raise ValueError(f'{stage} lacks dependencies for {name}: ' +
                                 ', '.join(sorted(missing)))
    print('All vendor_boot, recovery and system_dlkm dependencies present')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('dist', type=Path, help='flat sm8450_dist directory')
    parser.add_argument('--device', choices=('mayfly', 'marble'), default='mayfly')
    parser.add_argument('--lists', type=Path,
                        default=Path(__file__).resolve().parents[1] / 'sm8450-common')
    args = parser.parse_args()
    try:
        check_dist(args.dist, args.lists, args.device)
    except (OSError, ValueError, KeyError, struct.error, zlib.error, OverflowError) as err:
        sys.exit(f'{args.device} validation failed: {err}')
