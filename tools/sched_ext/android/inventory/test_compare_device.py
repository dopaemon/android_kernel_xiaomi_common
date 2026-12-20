# SPDX-License-Identifier: GPL-2.0-only
import unittest

from compare_device import compare


def sample(dataset, *rows):
    return dict(dataset=dataset, origin='device', exported=len(rows), available=len(rows),
                partial=False, columns=['path', 'mode'], rows=[list(row) for row in rows])


class ComparisonTests(unittest.TestCase):
    def test_classifies_modes_and_deduplicates_across_reports(self):
        clock = ('/sys/devices/system/cpu/cpufreq/policy12/walt/pl', '644')
        summary, rows = compare([
            sample('sys', clock, ('/sys/kernel/example', '644'),
                   ('/sys/module/example/parameters/flag', '444')),
            sample('controls', clock),
            sample('sysctl', ('/proc/sys/vm/swappiness', '644'),
                   ('/proc/sys/vm/drop_caches', '200'))
        ])
        self.assertEqual(summary['paths'], 5)
        self.assertEqual(summary['matched_templates'], 1)
        self.assertEqual(summary['by_status'], {'advanced-rule': 1, 'metadata-only': 1,
                                               'no-write-bit': 1, 'dedicated-editor': 1,
                                               'write-only': 1})
        self.assertEqual(summary['missing_datasets'], ['proc'])
        self.assertEqual(next(r[-1] for r in rows if r[0] == clock[0]), 'controls,sys')

    def test_incomplete_scan(self):
        report = sample('sys', ('/sys/devices/system/cpu/cpufreq/policy1bar/walt/pl', '644'))
        report['available'] = 12
        summary, rows = compare([report, dict(sample('proc'), partial=True)])
        self.assertEqual(summary['partial_or_filtered'], ['proc', 'sys'])
        self.assertEqual(rows[0][2], 'metadata-only')

    def test_rejects_invalid_reports(self):
        for data in [
            dict(sample('controls'), origin='templates'),
            dict(sample('sys'), exported=1),
            sample('sys', ('/sys/../dev', '644')),
            sample('sys', ('/sys/devices/../kernel', '644')),
            sample('sys', ('/sys/module/test', '999')),
            sample('sysctl', ('/sys/devices/foo', '644')),
            sample('proc', ('/proc/1/status', '400')),
        ]:
            with self.subTest(data=data), self.assertRaises(ValueError):
                compare([data])

    def test_named_families_and_real_device_parent(self):
        summary, rows = compare([sample('sys',
            ('/sys/kernel/slab/TCP/cpu_partial', '600'),
            ('/sys/kernel/slab/TCP/foo/min_partial', '600'),
            ('/sys/devices/virtual/bdi/7:12/read_ahead_kb', '644'),
            ('/sys/devices/platform/Fixed MDIO bus.0/power/control', '644'),
            ('/sys/devices/platform/Fixed MDIO bus.0/uevent', '644'),
            ('/sys/devices/not-a-device/power/control', '644'))])
        self.assertEqual(summary['by_status'], {'advanced-rule': 3, 'metadata-only': 3})
        self.assertIn('/sys/devices/**/power/control', [r[4] for r in rows])
        self.assertEqual(summary['matched_templates'], 3)

    def test_does_not_accept_qemu_or_template_rows_as_phone_evidence(self):
        report = sample('sys', ('/sys/kernel/slab/@/min_partial', '600'))
        with self.assertRaises(ValueError):
            compare([dict(report, origin='qemu')])
        self.assertEqual(compare([report])[1][0][2], 'metadata-only')
        with self.assertRaises(ValueError):
            compare([dict(report, rows=[{'/sys/a': 1, '644': 1}])])

    def test_network_tunables_and_default_only_limits(self):
        summary, _ = compare([
            sample('sysctl', ('/proc/sys/net/ipv4/neigh/wlan0/gc_stale_time', '644'),
                   ('/proc/sys/net/ipv6/neigh/default/interval_probe_time_ms', '644'),
                   ('/proc/sys/net/ipv6/neigh/lo/interval_probe_time_ms', '644'),
                   ('/proc/sys/net/ipv4/neigh/wlan0:0/gc_stale_time', '644')),
            sample('sys', ('/sys/devices/virtual/net/rmnet_data0/gro_flush_timeout', '644'),
                   ('/sys/devices/virtual/net/device_name_too_long/gro_flush_timeout', '644'))
        ])
        self.assertEqual(summary['by_status'], {'advanced-rule': 3, 'metadata-only': 3})

    def test_device_power_control_evidence(self):
        dev = '/sys/devices/platform/test'
        wq = '/sys/devices/virtual/workqueue/gpu'
        valid = [dev + '/power/wakeup', dev + '/audio/pmdown_time', wq + '/cpumask']
        missing = [dev + '/other/power/wakeup', dev + '/other/pmdown_time', wq + '_1/cpumask']
        siblings = [dev + '/uevent', dev + '/power/wakeup_count', dev + '/audio/dapm_widget',
                    dev + '/audio/uevent', dev + '/other/uevent', wq + '/per_cpu',
                    wq + '/max_active', wq + '_1/per_cpu']
        _, rows = compare([sample('sys', *((p, '644') for p in valid + missing),
                                  *((p, '444') for p in siblings))])
        self.assertEqual({r[0] for r in rows if r[2] == 'advanced-rule'}, set(valid))
        self.assertEqual({r[0] for r in rows if r[2] == 'metadata-only'}, set(missing))

    def test_neighbour_legacy_requires_same_report(self):
        for family in ('ipv4', 'ipv6'):
            for leaf, suffix in [('base_reachable_time', '_ms'), ('retrans_time', '_ms'),
                                 ('unres_qlen', '_bytes')]:
                path = f'/proc/sys/net/{family}/neigh/wlan0/{leaf}'
                legacy = (path, '644')
                peer = (path + suffix, '644')
                _, rows = compare([sample('sysctl', legacy, peer)])
                link = next(r for r in rows if r[0] == path)
                self.assertEqual(link[2], 'linked-editor')
                self.assertEqual(link[4], peer[0].replace('wlan0', '@'))
                for reports in [[sample('sysctl', legacy), sample('sysctl', peer)],
                                [sample('sysctl', legacy), sample('controls', peer)],
                                [sample('sysctl', legacy, (peer[0], '444'))],
                                [sample('sysctl', legacy, (peer[0].replace('wlan0', 'lo'), '644'))]]:
                    _, rows = compare(reports)
                    self.assertEqual(next(r[2] for r in rows if r[0] == path), 'metadata-only')

    def test_autosuspend_needs_readability_probe(self):
        delay = ('/sys/devices/platform/test/power/autosuspend_delay_ms', '644')
        sys = sample('sys', delay, ('/sys/devices/platform/test/uevent', '644'))
        self.assertEqual(compare([sys])[0]['matched_templates'], 0)
        probed, rows = compare([sys, sample('controls', delay)])
        self.assertEqual(probed['matched_templates'], 1)
        self.assertEqual(rows[0][2], 'advanced-rule')

    def test_command_candidates_are_never_value_controls(self):
        summary, rows = compare([sample('sys',
            ('/sys/kernel/slab/kmalloc-512/shrink', '600'),
            ('/sys/kernel/slab/kmalloc-512/validate', '600'),
            ('/sys/kernel/slab/kmalloc-512/skip_kfence', '600'),
            ('/sys/kernel/slab/@/shrink', '600'),
            ('/sys/kernel/slab/other/cache/validate', '600'),
            ('/sys/kernel/slab/other/shrink', '400'))])
        self.assertEqual(summary['by_status'],
                         {'action-candidate': 2, 'metadata-only': 3, 'no-write-bit': 1})
        self.assertEqual(summary['matched_templates'], 0)
        self.assertTrue(all(not r[4] for r in rows))

    def test_conf_policy_rejects_all(self):
        for family, leaf in [('ipv4', 'arp_evict_nocarrier'), ('ipv4', 'force_igmp_version'),
                             ('ipv6', 'ndisc_notify'), ('ipv6', 'force_mld_version'),
                             ('ipv6', 'dad_transmits'), ('ipv6', 'router_solicitations')]:
            paths = [(f'/proc/sys/net/{family}/conf/{scope}/{leaf}', '644')
                     for scope in ['default', 'wlan0', 'all', 'lo/sub']]
            summary, _ = compare([sample('sysctl', *paths)])
            self.assertEqual(summary['by_status'], {'advanced-rule': 2, 'metadata-only': 2})

    def test_conf_timers_exclude_all_but_include_default(self):
        summary, _ = compare([sample('sysctl',
            ('/proc/sys/net/ipv6/conf/default/router_solicitation_interval', '644'),
            ('/proc/sys/net/ipv6/conf/all/router_solicitation_interval', '644'),
            ('/proc/sys/net/ipv4/conf/all/igmpv2_unsolicited_report_interval', '644'),
            ('/proc/sys/net/ipv4/conf/lo/igmpv2_unsolicited_report_interval', '644'))])
        self.assertEqual(summary['by_status'], {'advanced-rule': 2, 'metadata-only': 2})

    def test_live_aliases_are_counted_once_with_the_canonical_path(self):
        device = '/sys/devices/platform/ufs/block/sdb/queue/nomerges'
        alias = '/sys/block/sdb/queue/nomerges'
        gpu = '/sys/devices/platform/kgsl/kgsl-3d0/min_clock_mhz'
        report = dict(sample('sys', (device, '644'), (gpu, '664')),
                      aliases={device: alias, gpu: '/sys/class/kgsl/kgsl-3d0/min_clock_mhz'})
        summary, rows = compare([report, sample('controls', (alias, '644'))])
        self.assertEqual(summary['by_status'], {'advanced-rule': 1, 'dedicated-editor': 1})
        self.assertEqual(summary['paths'], 2)
        self.assertEqual(next(row[-2:] for row in rows if row[0] == device), (alias, 'controls,sys'))
        self.assertEqual(next(row[4] for row in rows if row[0] == device), '/sys/block/@/queue/nomerges')
        with self.assertRaises(ValueError):
            compare([report, sample('controls', (alias, '444'))])

    def test_alias_rejects_missing_targets_malformed_names_and_conflicting_evidence(self):
        device = '/sys/devices/platform/ufs/block/sda/queue/iostats'
        alias = '/sys/block/sda/queue/iostats'
        report = sample('sys', (device, '644'))
        for aliases in [{device: '/sys/block/../iostats'}, {device: '/sys/block/sda/queue/nomerges'},
                        {device: '/tmp/iostats'}, {'/sys/devices/nonexistent/iostats': alias}]:
            with self.assertRaises(ValueError):
                compare([dict(report, aliases=aliases)])
        with self.assertRaises(ValueError):
            compare([dict(report, aliases={device: alias}),
                     dict(report, aliases={device: alias.replace('sda', 'sdb')})])

    def test_erofs_device_paths(self):
        summary, _ = compare([sample('sys',
            ('/sys/fs/erofs/dm-3/dir_ra_bytes', '644'),
            ('/sys/fs/erofs/loop0/sync_decompress', '644'),
            ('/sys/fs/erofs/features/sync_decompress', '644'),
            ('/sys/fs/erofs/dm-3/drop_caches', '200'))])
        self.assertEqual(summary['by_status'], {'advanced-rule': 2, 'metadata-only': 1, 'write-only': 1})

    def test_f2fs_requires_volume_in_same_scan_or_checked_controls(self):
        root = '/sys/fs/f2fs/'
        valid = ['dm-0', 'sda17', 'F2FS_userdata-backup.0']
        invalid = ['features', 'tuning', '@', 'disk:1', 'disk,1', 'a/b', 'bad name']
        paths = [(root + volume + '/readdir_ra', '644') for volume in valid + invalid]
        features = [(root + volume + '/features', '444') for volume in valid + invalid]
        missing = (root + 'loop0/readdir_ra', '644')
        template = root + '@/readdir_ra'
        for reports in [
            [sample('sys', *paths, *features, missing), sample('sys', (root + 'loop0/features', '444'))],
            [sample('controls', *paths), sample('sys', missing)],
        ]:
            summary, rows = compare(reports)
            self.assertEqual(summary['matched_templates'], 1)
            self.assertEqual({r[0] for r in rows if r[2:5] == ('advanced-rule', 'storage', template)},
                             {root + volume + '/readdir_ra' for volume in valid})
            self.assertEqual(summary['metadata_groups'], {'filesystem': len(invalid) + 1})
        for volume in ['', '.', '..']:
            with self.assertRaises(ValueError):
                compare([sample('sys', (root + volume + '/readdir_ra', '644'))])

    def test_ext4_workqueue_bounds(self):
        queue = '/sys/devices/virtual/workqueue/qcom,cam_virtual_cdm'
        rows = [(queue + '/per_cpu', '444'), (queue + '/nice', '644'),
                ('/sys/fs/ext4/sda17/mb_min_to_scan', '644'),
                ('/sys/fs/ext4/features/mb_min_to_scan', '644'),
                ('/sys/devices/virtual/workqueue/other/nice', '644')]
        summary, _ = compare([sample('sys', *rows)])
        self.assertEqual(summary['by_status'], {'advanced-rule': 2, 'metadata-only': 2, 'no-write-bit': 1})

    def test_queue_steering(self):
        dev = '/sys/devices/platform/soc/0:0.1/net/wlan0'
        q = dev + '/queues/'
        valid = ['rx-1/rps_cpus', 'rx-1/rps_flow_cnt', 'tx-0/xps_cpus',
                 'tx-1/xps_cpus', 'tx-1/xps_rxqs', 'tx-12/xps_rxqs']
        invalid = ['tx-0/rps_cpus', 'rx-0/xps_rxqs', 'tx-1/tx_maxrate',
                   'tx-a/xps_cpus', 'tx-1/sub/xps_rxqs']
        nodes = [(dev + '/uevent', '644'), (dev + '/ifindex', '444')]
        paths = [(q + leaf, '644') for leaf in valid + invalid]
        for subset in [[], nodes[:1], nodes[1:]]:
            summary, _ = compare([sample('sys', *(subset + paths))])
            self.assertEqual(summary['matched_templates'], 0)
        _, rows = compare([sample('sys', *(nodes + paths))])
        self.assertEqual({r[0] for r in rows if r[4]}, {q + leaf for leaf in valid})
        _, rows = compare([sample('sys', *nodes, (q + 'tx-0/xps_cpus', '644'))])
        self.assertFalse(any(r[4] for r in rows))

    def test_ext4_ratelimit_only_on_volumes(self):
        leaves = [level + '_ratelimit_' + suffix for level in ('msg', 'warning', 'err')
                  for suffix in ('burst', 'interval_ms')]
        valid = {'/sys/fs/ext4/dm-2/' + name for name in leaves}
        invalid = {'/sys/fs/ext4/features/' + name for name in leaves}
        invalid.update(['/sys/fs/ext4/dm-2/inode_goal', '/sys/fs/ext4/dm-2/last_trim_minblks'])
        _, rows = compare([sample('sys', *((p, '644') for p in valid | invalid))])
        self.assertEqual({r[0] for r in rows if r[4]}, valid)

    def test_bdi_precise_peer(self):
        for name in ('mtd-0', '7:0'):
            base = '/sys/devices/virtual/bdi/' + name + '/'
            for side in ('min', 'max'):
                forms = [(base + side + suffix, '644') for suffix in ('_bytes', '_ratio')]
                fine = base + side + '_ratio_fine'
                for siblings in [[], [(fine, '444')], [(fine, '200')]]:
                    s, _ = compare([sample('sys', *forms, *siblings)])
                    self.assertEqual(s['by_status']['metadata-only'], 2)
                s, rows = compare([sample('sys', *forms, (fine, '644'))])
                self.assertEqual(s['by_status'], {'advanced-rule': 1, 'linked-editor': 2})
                self.assertEqual({row[4] for row in rows}, {fine.replace(name, '@')})

    def test_bql_needs_tx_queue_and_netdev(self):
        dev = '/sys/devices/platform/soc/0:0.1/net/wlan0'
        queue = dev + '/queues/tx-10/byte_queue_limits/'
        s, rows = compare([sample('sys',
            (dev + '/uevent', '644'), (queue + 'inflight', '444'),
            (queue + 'hold_time', '644'), (queue + 'limit_max', '644'),
            (queue + 'limit_min', '644'), (queue + 'limit', '644'),
            (queue.replace('tx-10', 'tx-11') + 'hold_time', '644'),
            (queue.replace('tx-10', 'rx-10') + 'hold_time', '644'))])
        self.assertEqual(s['matched_templates'], 3)
        self.assertEqual(s['by_status']['advanced-rule'], 3)
        self.assertTrue(all(row[3] == 'network' for row in rows if row[4]))

    def test_unsupported_categories_exclude_editors_and_commands(self):
        summary, _ = compare([sample('sys',
            ('/sys/devices/virtual/thermal/foo/uevent', '644'),
            ('/sys/devices/virtual/thermal/foo/policy', '644'),
            ('/sys/devices/virtual/block/dm-2/queue/read_ahead_kb', '644'),
            ('/sys/kernel/slab/example/shrink', '600'),
            ('/sys/kernel/slab/example/skip_kfence', '600'),
            ('/sys/module/example/trigger', '200'))])
        self.assertEqual(summary['metadata_groups'], {'event': 1, 'thermal': 1, 'kfence': 1})
        self.assertEqual(summary['by_status']['advanced-rule'], 1)

    def test_conflicting_permissions(self):
        with self.assertRaises(ValueError):
            compare([sample('sys', ('/sys/example', '644'), ('/sys/example', '444'))])


if __name__ == '__main__':
    unittest.main()
