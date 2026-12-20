#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Compare device metadata exports with DoraCore control rules. Never open device paths."""
import argparse
import csv
import json
import re
from collections import Counter
from pathlib import Path

ASSETS = Path(__file__).resolve().parents[1] / 'android/app/src/main/assets'
PREFIX = {'sys': ('/sys/',), 'sysctl': ('/proc/sys/',),
          'proc': ('/proc/oplus', '/proc/game_opt/', '/proc/ufs_feature/'),
          'controls': ('/proc/', '/sys/')}
# Dedicated editors in lib/tuning.dart, with checks in toolkit.sh.
EDITORS = {
    'cpu': (
        r'/proc/sys/kernel/sched_(?:bore|cass_override_vendor)',
        r'/proc/sys/walt/(?:sched_boost|input_boost/(?:input_boost_ms|sched_boost_on_input))',
        r'/sys/devices/system/cpu/cpufreq/policy[0-9]+/(?:scaling_(?:governor|min_freq|max_freq)|walt/hispeed_freq)',
    ),
    'gpu': (
        r'/sys/class/kgsl/kgsl-3d0/(?:min_clock_mhz|max_clock_mhz|devfreq/governor)',
    ),
    'battery': (r'/sys/class/qcom-battery/(?:night_charging|input_suspend)',),
    'display': (r'/sys/class/backlight/panel0-backlight/brightness',
                r'/sys/devices/virtual/touch/touch_dev/gesture_double_tap_enabled'),
    'system': (
        r'/proc/sys/vm/(?:swappiness|vfs_cache_pressure|dirty_ratio|dirty_background_ratio|dirty_bytes|dirty_background_bytes)',
        r'/proc/sys/net/ipv4/tcp_congestion_control',
        r'/sys/kernel/mm/lru_gen/enabled', r'/sys/module/sbalance/parameters/enabled',
        r'/sys/module/oom_protect/parameters/(?:apps|unkillable)',
    ),
}


def read_rules():
    rules = {}
    for line in (ASSETS / 'controls.tsv').read_text(encoding='utf-8').splitlines():
        if not line or line.startswith('#'):
            continue
        path, group, _, _, _, _, origin = line.split('\t')
        if path in rules or path.count('#') > 1:
            raise ValueError(f'Ambiguous rule {path}')
        rules[path] = (group, origin)
    return rules


def validate(report):
    dataset = report.get('dataset')
    if (dataset not in PREFIX or report.get('origin') != 'device'
            or report.get('columns') != ['path', 'mode']):
        raise ValueError('Expected a device path report from sys, sysctl, proc or controls')
    rows = report['rows']
    if (not isinstance(rows, list) or type(report.get('exported')) is not int
            or type(report.get('available')) is not int or len(rows) != report['exported']
            or len(rows) > report['available'] or type(report.get('partial')) is not bool):
        raise ValueError('Inconsistent export metadata')
    for pair in rows:
        if not isinstance(pair, list) or len(pair) != 2 or not all(isinstance(v, str) for v in pair):
            raise ValueError('Malformed path and mode pair')
        path, mode = pair
        if (not path.startswith(PREFIX[dataset]) or set(path.split('/')[1:]) & {'', '.', '..'}
                or any(ord(ch) < 32 for ch in path) or not re.fullmatch('[0-7]{1,4}', mode)):
            raise ValueError('Malformed path or mode')
    aliases = report.get('aliases', {})
    if not isinstance(aliases, dict) or (aliases and dataset not in ('sys', 'controls')):
        raise ValueError('Expected a sysfs alias map')
    paths = {row[0] for row in rows}
    for target, alias in aliases.items():
        if (target not in paths or not target.startswith('/sys/devices/')
                or not isinstance(alias, str) or not alias.startswith(('/sys/class/', '/sys/block/'))
                or set(alias.split('/')[1:]) & {'', '.', '..'}
                or any(ord(ch) < 32 for ch in alias)
                or alias.split('/')[-1] != target.split('/')[-1]):
            raise ValueError('Invalid sysfs alias')
    return dataset, rows, report['partial'] or report['available'] != len(rows)


def metadata_group(path):
    """Group paths without editors using the same precedence as MetadataGroup."""
    if path.endswith('/uevent'):
        return 'event'
    if path.endswith('/power/autosuspend_delay_ms'):
        return 'autosuspend'
    if path.endswith('/driver_override'):
        return 'binding'
    if path.startswith('/sys/devices/virtual/thermal/'):
        return 'thermal'
    if path.startswith('/sys/kernel/slab/') and path.endswith('/skip_kfence'):
        return 'kfence'
    if path.endswith('/byte_queue_limits/limit'):
        return 'adaptive'
    if '/queues/tx-' in path and path.endswith(('/tx_maxrate', '/xps_cpus', '/xps_rxqs')):
        return 'tx'
    if path.startswith('/proc/sys/net/'):
        return 'network'
    if path.startswith('/sys/devices/virtual/bdi/'):
        return 'backing'
    if '/block/' in path and '/queue/' in path:
        return 'block'
    if path.startswith('/sys/fs/'):
        return 'filesystem'
    if path.startswith('/sys/module/'):
        return 'module'
    return 'other'


def compare(reports):
    rules = read_rules()
    patterns = []
    for path in rules:
        if '/net/@/queues/' in path:
            # Device directories allow a literal @. Expand their pattern last.
            pattern = re.escape(path).replace('/@/', r'/[a-zA-Z0-9_.-]{1,15}/')
            pattern = pattern.replace(re.escape('#'), r'[0-9]+')
            pattern = pattern.replace(re.escape('**'), r'[a-zA-Z0-9_.:@,+ -]+(?:/[a-zA-Z0-9_.:@,+ -]+)*')
            patterns.append((re.compile(pattern), path))
            continue
        if '#' in path:
            token, expr = '#', r'[0-9]+'
        elif '/@/' in path:
            token = '@'
            if '/bdi/' in path:
                expr = r'(?:[0-9]+:[0-9]+|mtd-[0-9]+)'
            elif path.startswith(('/sys/fs/ext4/', '/sys/devices/virtual/workqueue/')):
                expr = r'[a-zA-Z0-9_.,:-]+'
            elif path.startswith('/sys/fs/erofs/'):
                expr = r'[a-zA-Z0-9_.:-]+'
            elif path.startswith('/sys/fs/f2fs/'):
                expr = r'(?!(?:features|tuning)/)[a-zA-Z0-9_.-]+'
            elif path.startswith('/sys/block/'):
                expr = r'sd[a-z]+'
            elif '/slab/' in path:
                expr = r'[a-zA-Z0-9_.:@,+ -]+'
            else:
                expr = r'[a-zA-Z0-9_.-]{1,15}'
        elif '/**/' in path:
            token, expr = '**', r'[a-zA-Z0-9_.:@,+ -]+(?:/[a-zA-Z0-9_.:@,+ -]+)*'
        else:
            continue
        patterns.append((re.compile(expr.join(map(re.escape, path.split(token)))), path))
    editors = [(re.compile(p), group) for group in EDITORS for p in EDITORS[group]]
    covered, nodes, datasets, partial = set(), {}, set(), set()
    aliases, targets = {}, {}
    neighbor_peers = {}
    f2fs_nodes = set()
    modern_names = {'unres_qlen': 'unres_qlen_bytes', 'retrans_time': 'retrans_time_ms',
                    'base_reachable_time': 'base_reachable_time_ms'}
    for report in reports:
        kind, rows, incomplete = validate(report)
        if kind == 'sys':
            # A filtered scan must establish the volume in that same report.
            volumes = {path.rsplit('/', 1)[0] for path, _ in rows
                       if path.startswith('/sys/fs/f2fs/') and path.endswith('/features')}
            f2fs_nodes.update(path for path, _ in rows if path.startswith('/sys/fs/f2fs/')
                              and path.rsplit('/', 1)[0] in volumes)
        if kind == 'sysctl':
            writable = {path for path, mode in rows
                        if int(mode, 8) & 0o444 and int(mode, 8) & 0o222}
            for path in writable:
                parent, _, name = path.rpartition('/')
                if name in modern_names and re.fullmatch(
                        r'/proc/sys/net/ipv[46]/neigh/[a-zA-Z0-9_.-]{1,15}', parent):
                    peer = parent + '/' + modern_names[name]
                    if peer in writable:
                        neighbor_peers[path] = peer
        for target, alias in report.get('aliases', {}).items():
            if aliases.setdefault(target, alias) != alias or targets.setdefault(alias, target) != target:
                raise ValueError('Conflicting sysfs alias')
        if incomplete:
            partial.add(kind)
        datasets.add(kind)
        for path, mode in rows:
            mode = format(int(mode, 8), '03o')
            if path in nodes and nodes[path][0] != mode:
                raise ValueError(f'Conflicting modes for {path}')
            nodes.setdefault(path, (mode, set()))[1].add(kind)
    # A controls export uses the alias, a sysfs export uses the canonical path.
    # Merge only when this specific snapshot establishes their identity.
    for alias, target in targets.items():
        if alias in nodes:
            mode, sources = nodes.pop(alias)
            if nodes[target][0] != mode:
                raise ValueError(f'Conflicting modes for {target}')
            nodes[target][1].update(sources)
    results = []
    for path, (mode, sources) in sorted(nodes.items()):
        lookup = neighbor_peers.get(path, aliases.get(path, path))
        precision = re.fullmatch(r'(/sys/devices/virtual/bdi/(?:[0-9]+:[0-9]+|mtd-[0-9]+)/(min|max))_(?:bytes|ratio)', path)
        if precision and lookup == path:
            fine = precision[1] + '_ratio_fine'
            peer, origins = nodes.get(fine, ('0', set()))
            if int(peer, 8) & 0o444 and int(peer, 8) & 0o222 and 'sys' in origins:
                lookup = fine
        key = lookup if lookup in rules else next((p for rx, p in patterns if rx.fullmatch(lookup)), None)
        if '/@/' in lookup or '/**/' in lookup or '#' in lookup:
            key = None
        if lookup.startswith(('/sys/fs/erofs/features/', '/sys/fs/ext4/features/',
                              '/sys/devices/virtual/workqueue/features/')):
            key = None
        if (key and key.startswith('/sys/fs/f2fs/@/')
                and 'controls' not in sources and path not in f2fs_nodes):
            key = None
        if (key and key.startswith('/sys/devices/virtual/workqueue/@/')
                and 'controls' not in sources and lookup.rsplit('/', 1)[0] + '/per_cpu' not in nodes):
            key = None
        if (key == '/sys/devices/virtual/workqueue/@/cpumask' and 'controls' not in sources
                and path.rsplit('/', 1)[0] + '/max_active' not in nodes):
            key = None
        if key and '/conf/@/' in key and '/conf/all/' in path:
            key = None
        if key and '/**/' in key and 'controls' not in sources:
            queue = '/net/@/queues/' in key
            bql = '/byte_queue_limits/' in key
            leaf = path.rsplit('/', 1)[-1]
            parent = path.rsplit('/' if leaf == 'pmdown_time' else '/queues/' if queue else '/power/', 1)[0]
            if (parent + '/uevent' not in nodes or path.endswith('/autosuspend_delay_ms')
                    or (leaf == 'pmdown_time' and parent + '/dapm_widget' not in nodes)
                    or (leaf == 'wakeup' and parent + '/power/wakeup_count' not in nodes)
                    or (queue and not bql and parent + '/ifindex' not in nodes)
                    or (queue and leaf.startswith('xps_') and parent + '/queues/tx-1/' + leaf not in nodes)
                    or (bql and path.rsplit('/', 1)[0] + '/inflight' not in nodes)):
                key = None
        editor = next((group for rx, group in editors if rx.fullmatch(lookup)), '')
        group = origin = ''
        if key:
            covered.add(key)
            group, origin = rules[key]
        bits = int(mode, 8)
        if not bits & 0o222:
            state = 'no-write-bit'
        elif not bits & 0o444:
            state = 'write-only'
        elif (re.fullmatch(r'/sys/kernel/slab/[a-zA-Z0-9_.:@,+ -]+/(shrink|validate)', path)
              and '/@/' not in path):
            state = 'action-candidate'
            group = 'memory'
            origin = 'mm/slub.c:5931' if path.endswith('/shrink') else 'mm/slub.c:5888'
        elif key:
            state = 'linked-editor' if path in neighbor_peers or (precision and lookup != path) else 'advanced-rule'
        elif editor:
            state = 'dedicated-editor'
        else:
            state = 'metadata-only'
            group = metadata_group(path)
        results.append((path, mode, state, group or editor, key or '', origin,
                        aliases.get(path, ''), ','.join(sorted(sources))))
    summary = {'paths': len(results), 'by_status': dict(Counter(r[2] for r in results)),
               'metadata_groups': dict(Counter(r[3] for r in results if r[2] == 'metadata-only')),
               'datasets': sorted(datasets), 'partial_or_filtered': sorted(partial),
               'missing_datasets': sorted(PREFIX.keys() - datasets),
               'templates': len(rules), 'matched_templates': len(covered),
               'unobserved_templates': sorted(rules.keys() - covered)}
    return summary, results


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('reports', type=Path, nargs='+')
    parser.add_argument('--out', type=Path, required=True, help='New report directory')
    args = parser.parse_args()
    try:
        summary, rows = compare(json.loads(path.read_text(encoding='utf-8')) for path in args.reports)
    except (ValueError, KeyError, TypeError, AttributeError, OSError) as exc:
        parser.error(str(exc))
    args.out.mkdir(parents=True, exist_ok=False)
    with (args.out / 'paths.tsv').open('w', newline='', encoding='utf-8') as out:
        writer = csv.writer(out, delimiter='\t', lineterminator='\n')
        writer.writerow(('path', 'mode', 'status', 'group', 'template', 'source', 'alias', 'datasets'))
        writer.writerows(rows)
    (args.out / 'summary.json').write_text(json.dumps(summary, indent=2) + '\n', encoding='utf-8')
    print({k: v for k, v in summary.items() if k != 'unobserved_templates'})


if __name__ == '__main__':
    main()
