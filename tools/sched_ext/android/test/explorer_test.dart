// SPDX-License-Identifier: GPL-2.0-only
import 'dart:async' show Completer;
import 'dart:io';
import 'dart:convert';
import 'package:doracore_toolkit/main.dart';
import 'package:flutter/services.dart' show MethodChannel;
import 'package:doracore_toolkit/console.dart';
import 'package:doracore_toolkit/explorer.dart';
import 'package:doracore_toolkit/kernel_index.dart';
import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';

final catalog = KernelIndex.decodeWithSnapshot((
  File('assets/kernel.json').readAsStringSync(),
  File('android/app/src/main/assets/controls.tsv').readAsStringSync(),
  File('assets/qemu.tsv').readAsStringSync(),
  File('assets/qemu-controls.tsv').readAsStringSync(),
));

class ChannelConsole extends Console {
  String fixture = '644\t/proc/sys/kernel/sched_burst_smoothness';
  @override
  Future<KernelIndex> loadIndex() async => catalog;
  @override
  Future<ScanResult> scan(Dataset source) async => ScanResult(
    KernelIndex.parseLive((source, fixture, catalog.rules)),
    false,
  );
}

class Demo extends Console {
  final changes = <List<String>>[];
  final actions = <(String, bool)>[];
  int delayScans = 0;
  Future<DelayScan>? delays;
  @override
  Future<DelayScan> checkAutosuspend() {
    delayScans++;
    return delays!;
  }

  bool debug = false;
  Completer<void>? pendingProbe;
  @override
  Future<void> slabAction(String path, {required bool execute}) async {
    actions.add((path, execute));
    if (!execute && pendingProbe != null) await pendingProbe!.future;
    if (!debug && path.endsWith('/validate')) {
      throw const ExploreFailure('debug_disabled');
    }
  }

  final results = <Dataset, Future<ScanResult>>{};
  Completer<String>? pendingWrite;
  bool stale = false;
  final readings = <String, String>{};
  @override
  Future<KernelIndex> loadIndex() async => catalog;
  @override
  Future<ScanResult> scan(Dataset source) async {
    if (results.containsKey(source)) return results[source]!;
    return ScanResult(
      KernelIndex.parseLive((
        source,
        '644\t/proc/sys/kernel/sched_burst_smoothness\n444\t/sys/kernel/example',
        catalog.rules,
      )),
      false,
    );
  }

  List<int> choices = const [];
  @override
  Future<NodeReading> readNode(String path, {String? target}) async =>
      NodeReading(
        readings[path] ??
            (path.endsWith('_time_ms')
                ? '10000'
                : path.endsWith('/tcp_rmem')
                ? '4096 131072 6291456'
                : '1'),
        choices: choices,
      );
  @override
  Future<String> changeNode(
    String path,
    String value,
    String previous, {
    String? target,
  }) async {
    changes.add([path, value, previous]);
    if (pendingWrite != null) return pendingWrite!.future;
    if (stale) throw const ExploreFailure('stale');
    return value;
  }

  @override
  String t(String key) => key;
}

void main() {
  test('dedicated editor paths route only to the corresponding page', () {
    for (final pair in {
      '/proc/sys/kernel/sched_bore': 'cpu',
      '/sys/devices/system/cpu/cpufreq/policy6/scaling_max_freq': 'cpu',
      '/sys/class/kgsl/kgsl-3d0/devfreq/governor': 'gpu',
      '/sys/class/qcom-battery/night_charging': 'battery',
      '/sys/class/backlight/panel0-backlight/brightness': 'display',
      '/proc/sys/vm/swappiness': 'system',
    }.entries) {
      expect(editorFor(pair.key), pair.value);
      expect(editorFor('${pair.key}/other'), isNull);
    }
    expect(editorFor('/proc/sys/kernel/sched_burst_penalty_scale'), isNull);
  });

  testWidgets('live swappiness opens its page without writing', (tester) async {
    final c = Demo()..root = true;
    addTearDown(c.dispose);
    c.results[Dataset.sysctl] = Future.value(
      const ScanResult([
        EntryData(
          '/proc/sys/vm/swappiness',
          'swappiness',
          '644',
          writable: true,
        ),
      ], false),
    );
    String? selected;
    await tester.pumpWidget(
      MaterialApp(
        home: Scaffold(
          body: Builder(
            builder: (context) => TextButton(
              onPressed: () =>
                  openExplorer(context, c, (target) => selected = target),
              child: const Text('Explore'),
            ),
          ),
        ),
      ),
    );
    await tester.tap(find.text('Explore'));
    await tester.pumpAndSettle();
    await tester.tap(find.byKey(const Key('tab-sysctl')));
    await tester.pumpAndSettle();
    await tester.tap(find.text('swappiness'));
    await tester.pumpAndSettle();
    expect(selected, 'system');
    expect(c.changes, isEmpty);
  });
  test('filtered export labels source and omits node contents', () {
    final payload = jsonDecode(
      utf8.decode(
        encodeReport((
          dataset: Dataset.sys,
          revision: 'reference revision',
          device: true,
          partial: true,
          total: 330,
          rows: const [EntryData('/sys/name', 'sensitive', '644')],
        )),
      ),
    );
    expect(payload['available'], 330);
    expect(payload['exported'], 1);
    expect(payload['origin'], 'device');
    expect(payload['partial'], true);
    expect(payload['revision'], null);
    expect(payload['rows'], [
      ['/sys/name', '644'],
    ]);
  });

  test('export keeps build and template metadata separate', () {
    for (final ds in [
      Dataset.built,
      Dataset.packaged,
      Dataset.controls,
      Dataset.source,
    ]) {
      final rows = ds == Dataset.controls
          ? catalog.templates
          : catalog.datasets[ds]!;
      final payload = jsonDecode(
        utf8.decode(
          encodeReport((
            dataset: ds,
            revision: catalog.revisionFor(ds),
            device: false,
            partial: false,
            total: rows.length,
            rows: rows,
          )),
        ),
      );
      expect(
        payload['origin'],
        ds == Dataset.controls ? 'templates' : 'reference',
      );
      if (ds == Dataset.source) {
        expect(payload['revision'], catalog.sourceRevision);
        expect(payload['revision'], isNot(catalog.revision));
        expect(
          rows.any(
            (r) =>
                r.detail.startsWith('mm/damon/sysfs.c:') &&
                r.name == 'refresh_ms',
          ),
          true,
        );
      } else if (ds != Dataset.controls) {
        expect(payload['revision'], catalog.revision);
      }
      expect(payload['rows'].length, rows.length);
      expect(payload['rows'].first.length, payload['columns'].length);
    }
  });

  test('build evidence and supported templates remain distinct', () {
    expect(
      catalog.datasets[Dataset.packaged]!.map((e) => e.name),
      contains('sched-walt.ko'),
    );
    expect(
      catalog.datasets[Dataset.built]!
          .where((e) => e.name == 'CONFIG_SCHED_BORE')
          .single
          .tag,
      'y',
    );
    expect(catalog.datasets[Dataset.source]!.length, greaterThan(10000));
    expect(catalog.templates.every((e) => !e.writable), true);
    expect(
      catalog.rules.map((r) => r.path).toSet().length,
      catalog.rules.length,
    );
    for (final rule in catalog.rules) {
      expect(rule.path.contains('..'), false);
      expect(rule.path.split('#').length, lessThanOrEqualTo(2));
      expect(
        rule.matches(
          rule.path
              .replaceAll('#', '12')
              .replaceAll(
                '/@/',
                rule.path.contains('/bdi/')
                    ? '/1:0/'
                    : rule.path.startsWith('/sys/block/')
                    ? '/sdb/'
                    : '/eth0/',
              )
              .replaceAll('/**/', '/platform/device0/'),
        ),
        true,
      );
      expect(rule.matches('${rule.path}x'), false);
      if (rule.mask) {
        expect(rule.accepts('ffffffff'), isTrue);
        expect(rule.accepts('100000000'), isFalse);
      } else if (rule.vector) {
        expect(rule.accepts('1 2'), false);
      } else if (rule.numeric) {
        final bounds = rule.spec.split(':').map(int.parse).toList();
        for (final n in bounds) {
          expect(rule.accepts(n.toString()), true);
        }
        expect(rule.accepts((bounds.last + 1).toString()), false);
        expect(rule.accepts((bounds.first - 1).toString()), false);
        expect(rule.accepts('00'), false);
        expect(rule.accepts('-0'), false);
      } else {
        for (final v in rule.spec.split('|')) {
          expect(rule.accepts(v), true);
        }
      }
      expect(rule.accepts(''), false);
    }
  });

  test(
    'alias routing keeps physical inventory paths with verified editors',
    () {
      const alias = '/sys/block/sdb/queue/iostats';
      const node = '/sys/devices/platform/ufs/block/sdb/queue/iostats';
      const gpu = '/sys/class/kgsl/kgsl-3d0/min_clock_mhz';
      const physical =
          '/sys/devices/platform/adreno/kgsl/kgsl-3d0/min_clock_mhz';
      final rows = KernelIndex.parseLive((
        Dataset.sys,
        '644\t$node\t$alias\n644\t$physical\t$gpu',
        catalog.rules,
      ));
      final row = rows.singleWhere((e) => e.name == node);
      expect(row.rule?.path, '/sys/block/@/queue/iostats');
      expect(row.hasEditor, isTrue);
      expect(row.contains(alias), isTrue);
      expect(row.controlPath, alias);
      expect(row.target, node);
      final clock = rows.singleWhere((e) => e.name == physical);
      expect(clock.hasEditor, isTrue);
      expect(editorFor(clock.controlPath), 'gpu');
      final report = jsonDecode(
        utf8.decode(
          encodeReport((
            dataset: Dataset.sys,
            revision: catalog.revision,
            device: true,
            partial: false,
            total: 2,
            rows: [row],
          )),
        ),
      );
      expect(report['aliases'], {node: alias});
      expect(report['rows'], [
        [node, '644'],
      ]);
      for (final bad in [
        'sda1',
        'sd',
        'sdA',
        'sdx/../sda',
        'sdb/queue/other',
      ]) {
        expect(row.rule!.matches('/sys/block/$bad/queue/iostats'), false);
      }
      expect(row.rule!.matches('/sys/block/sdaa/queue/iostats'), true);
      expect(editorFor('/sys/class/kgsl/kgsl-3d0/throttling'), isNull);
    },
  );

  test('alias lookup is unavailable for offline rows and mismatched leaves', () {
    const path = '/sys/devices/platform/ufs/block/sdb/queue/iostats';
    final rows = KernelIndex.parseLive((
      Dataset.sys,
      '644\t$path\t/sys/block/sdb/queue/nomerges\n644\t$path\t/sys/block/sda/../sdb/queue/iostats',
      catalog.rules,
    ));
    expect(rows.every((row) => row.alias == null && !row.hasEditor), true);
    expect(
      KernelIndex.parseLive((
        Dataset.qemu,
        '644\t$path\t/sys/block/sdb/queue/iostats',
        catalog.rules,
      )),
      isEmpty,
    );
  });

  testWidgets(
    'physical sysfs rows pin the target on both read and confirmed write',
    (tester) async {
      const channel = MethodChannel('dev.doracore.scx/control');
      const alias = '/sys/block/sdb/queue/nomerges';
      const path = '/sys/devices/platform/ufs/block/sdb/queue/nomerges';
      final c = ChannelConsole()
        ..root = true
        ..fixture = '644\t$path\t$alias';
      addTearDown(c.dispose);
      final bridge =
          TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger;
      final calls = <List<String>>[];
      bridge.setMockMethodCallHandler(channel, (call) async {
        final args = List<String>.from(call.arguments['args'] as List);
        calls.add(args);
        return {
          'error': '',
          'data': {
            'DC_STATUS': 'ok',
            'DC_VALUE': args.first == 'read' ? '0' : '1',
            'DC_DISKSEQ': '73',
          },
        };
      });
      addTearDown(() => bridge.setMockMethodCallHandler(channel, null));
      await tester.pumpWidget(MaterialApp(home: KernelExplorer(c)));
      await tester.pumpAndSettle();
      await tester.tap(find.byKey(const Key('tab-sys')));
      await tester.pumpAndSettle();
      await tester.tap(find.textContaining(alias));
      await tester.pumpAndSettle();
      expect(calls, [
        ['read', alias, path],
      ]);
      await tester.tap(find.text('1'));
      await tester.pumpAndSettle();
      await tester.tap(find.text('apply'));
      await tester.pumpAndSettle();
      expect(calls.length, 1);
      await tester.tap(find.text('apply').last);
      await tester.pumpAndSettle();
      expect(calls.last, ['write', alias, '1', '0', 'diskseq=73:$path']);
    },
  );

  testWidgets(
    'Controls pins the original disk and requests rescan after reassignment',
    (tester) async {
      const channel = MethodChannel('dev.doracore.scx/control');
      const alias = '/sys/block/sdb/queue/scheduler';
      const original = '/sys/devices/platform/ufs/block/sdb/queue/scheduler';
      const replacement =
          '/sys/devices/platform/different/block/sdb/queue/scheduler';
      final c = ChannelConsole()
        ..root = true
        ..fixture = '644\t$original\t$alias';
      addTearDown(c.dispose);
      final bridge =
          TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger;
      final calls = <List<String>>[];
      bridge.setMockMethodCallHandler(channel, (call) async {
        final args = List<String>.from(call.arguments['args'] as List);
        calls.add(args);
        if (args.first == 'write') {
          return {'error': 'changed_target', 'data': {}};
        }
        return {
          'error': '',
          'data': {
            'DC_STATUS': 'ok',
            'DC_VALUE': 'bfq',
            'DC_DISKSEQ': '25',
            'DC_ACTIVE': 'bfq',
            'DC_SCHEDULERS': 'none kyber [bfq]',
          },
        };
      });
      addTearDown(() => bridge.setMockMethodCallHandler(channel, null));
      await tester.pumpWidget(MaterialApp(home: KernelExplorer(c)));
      await tester.pumpAndSettle();
      await tester.tap(find.textContaining(alias));
      await tester.pumpAndSettle();
      expect(calls.single, ['read', alias, original]);
      await tester.tap(find.text('kyber'));
      await tester.pumpAndSettle();
      await tester.tap(find.text('apply'));
      await tester.pumpAndSettle();
      c.fixture = '644\t$replacement\t$alias';
      await tester.tap(find.text('apply').last);
      await tester.pumpAndSettle();
      expect(calls.last, [
        'write',
        alias,
        'kyber',
        'bfq',
        'diskseq=25:$original',
      ]);
      expect(find.textContaining('Thiết bị đã thay đổi'), findsOneWidget);
      expect(find.text('Đọc lại'), findsNothing);
      await tester.tap(find.text('Quét lại'));
      await tester.pumpAndSettle();
      expect(find.textContaining(replacement), findsOneWidget);
      expect(calls.length, 2);
    },
  );

  test(
    'EROFS uses per-mount controls and never edits features or drop_caches',
    () {
      final matched = KernelIndex.parseLive((
        Dataset.sys,
        '644\t/sys/fs/erofs/dm-1/sync_decompress\n644\t/sys/fs/erofs/loop0/dir_ra_bytes\n644\t/sys/fs/erofs/features/dir_ra_bytes\n200\t/sys/fs/erofs/dm-1/drop_caches\n644\t/sys/fs/erofs/sub/dir/sync_decompress',
        catalog.rules,
      ));
      expect(
        matched.where((r) => r.hasEditor).map((r) => r.name),
        unorderedEquals([
          '/sys/fs/erofs/dm-1/sync_decompress',
          '/sys/fs/erofs/loop0/dir_ra_bytes',
        ]),
      );
      expect(
        catalog.datasets[Dataset.source]!.any(
          (r) =>
              r.name == 'dir_ra_bytes' &&
              r.detail.startsWith('fs/erofs/sysfs.c:'),
        ),
        true,
      );
    },
  );

  test(
    'F2FS templates match a single volume name and exclude global directories',
    () {
      const root = '/sys/fs/f2fs';
      final rules = catalog.rules.where((r) => r.f2fs);
      expect(rules, hasLength(37));
      for (final rule in rules) {
        final leaf = rule.path.split('/').last;
        for (final volume in ['dm-0', 'sda17', 'F2FS_userdata-backup.0']) {
          expect(rule.matches('$root/$volume/$leaf'), isTrue);
        }
        for (final name in [
          '',
          '.',
          '..',
          'features',
          'tuning',
          '@',
          'disk:1',
          'disk,1',
          'a/b',
          'bad name',
        ]) {
          expect(rule.matches('$root/$name/$leaf'), isFalse);
        }
      }
    },
  );

  test('F2FS needs sibling features unless the shell verified the volume', () {
    const root = '/sys/fs/f2fs';
    const dm = '$root/dm-0/readdir_ra';
    const disk = '$root/sda17/cp_interval';
    const missing = '$root/loop0/readdir_ra';
    const nodes = '644\t$dm\n644\t$disk\n644\t$missing';
    const raw =
        '$nodes\n444\t$root/dm-0/features\n444\t$root/sda17/features'
        '\nbad\t$root/loop0/features\n444\t$root/loop1/features';
    Iterable<String> editors(Dataset ds, String scan, {Set<String>? scanned}) =>
        KernelIndex.parseLive(
          (ds, scan, catalog.rules),
          scanned: scanned,
        ).where((row) => row.hasEditor).map((row) => row.name);

    expect(editors(Dataset.sys, raw), unorderedEquals([dm, disk]));
    expect(editors(Dataset.sys, nodes), isEmpty);
    expect(
      editors(Dataset.controls, nodes),
      unorderedEquals([dm, disk, missing]),
    );
    expect(editors(Dataset.qemu, raw, scanned: {'644\t$dm', '644\t$missing'}), [
      dm,
    ]);
  });

  test(
    'workqueue requires per_cpu evidence and EXT4 rejects feature files',
    () {
      const queue = '/sys/devices/virtual/workqueue/qcom,cam_virtual_cdm';
      const valid = [
        '$queue/affinity_scope',
        '$queue/cpumask',
        '$queue/max_active',
        '/sys/fs/ext4/dm-2/mb_stats',
        '/sys/fs/ext4/sda17/inode_readahead_blks',
      ];
      const invalid = [
        '/sys/fs/ext4/features/mb_stats',
        '/sys/fs/ext4/a/b/mb_stats',
        '/sys/devices/virtual/workqueue/unknown/nice',
      ];
      final items = KernelIndex.parseLive((
        Dataset.sys,
        [
          ...valid,
          ...invalid,
          '$queue/per_cpu',
        ].map((name) => '644\t$name').join('\n'),
        catalog.rules,
      ));
      expect(
        items.where((row) => row.hasEditor).map((row) => row.name),
        unorderedEquals(valid),
      );
      expect(
        items
            .singleWhere((row) => row.name.endsWith('/affinity_scope'))
            .rule!
            .accepts('default'),
        true,
      );
    },
  );

  testWidgets(
    'queue write stays pinned to the interface seen before confirmation',
    (tester) async {
      const channel = MethodChannel('dev.doracore.scx/control');
      const path = '/sys/devices/virtual/net/dummy0/queues/tx-1/xps_cpus';
      final c = ChannelConsole()
        ..root = true
        ..fixture = '644\t$path';
      addTearDown(c.dispose);
      final bridge =
          TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger;
      final calls = <List<String>>[];
      bridge.setMockMethodCallHandler(channel, (call) async {
        final args = List<String>.from(call.arguments['args'] as List);
        calls.add(args);
        if (args.first == 'write') {
          return {'error': 'changed_target', 'data': {}};
        }
        return {
          'error': '',
          'data': {
            'DC_STATUS': 'ok',
            'DC_VALUE': '1',
            'DC_IFINDEX': '17',
            'DC_CHOICES': '0,2,3',
          },
        };
      });
      addTearDown(() => bridge.setMockMethodCallHandler(channel, null));
      await tester.pumpWidget(MaterialApp(home: KernelExplorer(c)));
      await tester.pumpAndSettle();
      await tester.tap(find.text(path));
      await tester.pumpAndSettle();
      expect(find.byKey(const Key('mask-1')), findsNothing);
      await tester.tap(find.byKey(const Key('mask-2')));
      await tester.pumpAndSettle();
      await tester.tap(find.text('apply'));
      await tester.pumpAndSettle();
      expect(find.textContaining('0x1 → 0x5'), findsOneWidget);
      expect(calls, [
        ['read', path],
      ]);
      await tester.tap(find.text('apply').last);
      await tester.pumpAndSettle();
      expect(calls.last, ['write', path, '5', '1', 'ifindex=17']);
      expect(find.text('Quét lại'), findsOneWidget);
      expect(find.byKey(const Key('mask-2')), findsNothing);
    },
  );

  test('masks require canonical hex and a complete, bounded list', () {
    final r = catalog.rules.firstWhere((r) => r.mask);
    for (final s in ['0', '3', 'a', '80000000', 'ffffffff']) {
      expect(r.accepts(s), true);
    }
    for (final s in [
      '',
      '00',
      'aF',
      '-1',
      '0x1',
      ' 1',
      '1,0',
      'ff\n',
      '100000000',
    ]) {
      expect(r.accepts(s), false);
    }
    for (final ids in [
      <int>[],
      [0, 0],
      [-1],
      [32],
    ]) {
      expect(NodeReading('0', choices: ids).allows('0'), false);
    }
    const sparse = NodeReading('0', choices: [0, 3, 31]);
    expect(sparse.allows('80000009'), true);
    expect(sparse.allows('f'), false);
  });

  test('steering matches real network queues with the expected direction', () {
    const dev = '/sys/devices/platform/soc/0:0.1/net/wlan0';
    const q = '$dev/queues';
    const valid = [
      '$q/tx-0/xps_cpus',
      '$q/tx-1/xps_cpus',
      '$q/tx-1/xps_rxqs',
      '$q/rx-1/rps_cpus',
      '$q/rx-0/rps_flow_cnt',
    ];
    final items = KernelIndex.parseLive((
      Dataset.sys,
      [
        ...valid,
        '$dev/ifindex',
        '$dev/uevent',
        '$q/tx-10/rps_cpus',
        '$q/rx-0/xps_rxqs',
        '$q/tx-1/tx_maxrate',
        '$q/tx-0x/xps_cpus',
        '$q/rx-1/extra/rps_cpus',
        '$q/rx-1/rps_cpus/other',
        '/sys/devices/virtual/net/lo/uevent',
        '/sys/devices/virtual/net/lo/ifindex',
        '/sys/devices/virtual/net/lo/queues/tx-0/xps_cpus',
        '/sys/devices/virtual/net/bad/queues/rx-0/rps_cpus',
      ].map((p) => '644\t$p').join('\n'),
      catalog.rules,
    ));
    expect(
      items.where((r) => r.hasEditor).map((r) => r.name),
      unorderedEquals(valid),
    );
    expect(
      items.singleWhere((r) => r.name == valid[3]).queueLabel,
      'wlan0 · rx-1',
    );
  });

  test('EXT4 uses raw ticks and bounded log bursts', () {
    for (final k in ['err', 'warning', 'msg']) {
      for (final interval in [true, false]) {
        final leaf = '${k}_ratelimit_${interval ? "interval_ms" : "burst"}';
        final r = catalog.rules.singleWhere(
          (r) => r.matches('/sys/fs/ext4/dm-2/$leaf'),
        );
        expect(r.matches('/sys/fs/ext4/features/$leaf'), false);
        expect(r.matches('/sys/fs/ext4/dm-2/sub/$leaf'), false);
        expect(r.unit, interval ? 'jiffies' : '');
        expect(r.accepts(interval ? '1250' : '10'), true);
        expect(r.accepts('0'), false);
        expect(r.accepts('010'), false);
      }
    }
  });

  Future<Demo> openNode(
    WidgetTester tester,
    String path,
    String value,
    bool vi, [
    List<int> choices = const [],
  ]) async {
    tester.view.devicePixelRatio = 1;
    tester.view.physicalSize = const Size(320, 690);
    addTearDown(tester.view.reset);
    final c = Demo()
      ..vi = vi
      ..root = true
      ..choices = choices;
    addTearDown(c.dispose);
    c.readings[path] = value;
    c.results[Dataset.controls] = Future.value(
      ScanResult(
        KernelIndex.parseLive((Dataset.controls, '644\t$path', catalog.rules)),
        false,
      ),
    );
    await tester.pumpWidget(MaterialApp(home: KernelExplorer(c)));
    await tester.pumpAndSettle();
    await tester.tap(find.text(path));
    await tester.pumpAndSettle();
    return c;
  }

  for (final vi in [true, false]) {
    for (final rx in [true, false]) {
      testWidgets(
        'sparse ${rx ? "RX" : "CPU"} chips confirm correct bitmap vi=$vi',
        (tester) async {
          final path =
              '/sys/devices/virtual/net/test0/queues/tx-0/${rx ? "xps_rxqs" : "xps_cpus"}';
          final c = await openNode(tester, path, '1', vi, [0, 2, 3, 5, 7, 31]);
          expect(find.text(rx ? 'RX 2' : 'CPU 2'), findsOneWidget);
          expect(find.byKey(const Key('mask-1')), findsNothing);
          await tester.tap(find.byKey(const Key('mask-0')));
          await tester.pumpAndSettle();
          expect(
            find.textContaining(vi ? 'Tắt ánh xạ' : 'Mapping off'),
            findsOneWidget,
          );
          for (final i in [3, 31]) {
            final chip = find.byKey(Key('mask-$i'));
            await tester.ensureVisible(chip);
            await tester.tap(chip);
            await tester.pumpAndSettle();
          }
          expect(find.textContaining('0x80000008'), findsOneWidget);
          await tester.ensureVisible(find.text('apply'));
          await tester.tap(find.text('apply'));
          await tester.pumpAndSettle();
          expect(c.changes, isEmpty);
          await tester.tap(find.text('apply').last);
          await tester.pumpAndSettle();
          expect(c.changes.single, [path, '80000008', '1']);
          expect(tester.takeException(), isNull);
        },
      );
    }
    testWidgets('EXT4 tick conversion vi=$vi', (tester) async {
      await openNode(
        tester,
        '/sys/fs/ext4/dm-2/err_ratelimit_interval_ms',
        '1250',
        vi,
      );
      expect(find.textContaining('HZ=250'), findsOneWidget);
      expect(find.textContaining(vi ? '5 giây' : '5 seconds'), findsOneWidget);
    });
  }
  testWidgets('a mask without online IDs cannot be applied', (tester) async {
    await openNode(tester, '/proc/sys/net/core/rps_default_mask', '0', true);
    expect(find.text('apply'), findsNothing);
    expect(find.byType(FilterChip), findsNothing);
  });
  test('queue templates only match TX queues with netdev and BQL evidence', () {
    const dev = '/sys/devices/platform/soc/0:0.1/net/wlan0';
    const q = '$dev/queues/tx-10/byte_queue_limits';
    const ok = ['$q/limit_min', '$q/limit_max', '$q/hold_time'];
    const invalid = [
      '$q/inflight',
      '$q/limit',
      '$dev/queues/rx-10/byte_queue_limits/hold_time',
      '$dev/queues/tx-2/byte_queue_limits/limit_min',
      '$dev/queues/tx-0x/byte_queue_limits/limit_max',
    ];
    final items = KernelIndex.parseLive((
      Dataset.sys,
      [...ok, ...invalid, '$dev/uevent'].map((p) => '644\t$p').join('\n'),
      catalog.rules,
    ));
    expect(
      items.where((r) => r.hasEditor).map((r) => r.name),
      unorderedEquals(ok),
    );
    final low = items.singleWhere((r) => r.name == '$q/limit_min');
    expect(low.queueLabel, 'wlan0 · tx-10');
    expect(low.rule!.accepts('1879048192'), isTrue);
    expect(low.rule!.accepts('1879048193'), isFalse);
    expect(
      items.singleWhere((r) => r.name == '$q/hold_time').rule!.accepts('101'),
      false,
    );
  });
  test('CPU idle always leaves state 0 outside the registry', () {
    final idle = catalog.rules.singleWhere(
      (r) => r.path.endsWith('/cpuidle/state1/disable'),
    );
    expect(
      idle.matches('/sys/devices/system/cpu/cpu7/cpuidle/state1/disable'),
      isTrue,
    );
    expect(
      idle.matches('/sys/devices/system/cpu/cpu7/cpuidle/state0/disable'),
      isFalse,
    );
    final threshold = catalog.rules.singleWhere(
      (r) => r.path.endsWith('/core_ctl/task_thres'),
    );
    expect(threshold.accepts('4294967295'), true);
    expect(threshold.accepts('4294967296'), false);
  });

  test('interface families restrict names and default-only leaves', () {
    final accepted = [
      '/proc/sys/net/ipv4/neigh/default/gc_thresh2',
      '/proc/sys/net/ipv4/neigh/wlan0/gc_stale_time',
      '/proc/sys/net/ipv6/neigh/rmnet_data1.20/base_reachable_time_ms',
      '/sys/devices/virtual/net/ifb0/napi_defer_hard_irqs',
      '/sys/devices/virtual/bdi/7:0/min_ratio_fine',
    ];
    final rejected = [
      '/proc/sys/net/ipv4/neigh/wlan0/gc_thresh2',
      '/proc/sys/net/ipv4/neigh/lo/interval_probe_time_ms',
      '/proc/sys/net/ipv6/neigh/a/b/gc_stale_time',
      '/proc/sys/net/ipv6/neigh/too_long_for_net/gc_stale_time',
      '/proc/sys/net/ipv4/neigh/../gc_stale_time',
      '/sys/devices/virtual/net/lo/flags',
      '/sys/devices/virtual/bdi/7:/min_ratio_fine',
    ];
    for (final p in [...accepted, ...rejected]) {
      expect(
        catalog.rules.where((r) => r.matches(p)).length,
        accepted.contains(p) ? 1 : 0,
        reason: p,
      );
    }
  });

  test('only a matching writable BDI peer can supply the exact ratio editor', () {
    const base = '/sys/devices/virtual/bdi';
    for (final id in ['7:0', 'mtd-0']) {
      final p = '$base/$id';
      final rows = KernelIndex.parseLive((
        Dataset.sys,
        '644\t$p/min_bytes\n644\t$p/min_ratio\n644\t$p/min_ratio_fine\n644\t$p/max_ratio\n444\t$p/max_ratio_fine\n644\t$base/7:1/min_bytes',
        catalog.rules,
      ));
      final linked = rows.where((r) => r.preciseRatio != null);
      expect(
        linked.map((r) => r.name),
        unorderedEquals(['$p/min_bytes', '$p/min_ratio']),
      );
      for (final r in linked) {
        expect(r.controlPath, '$p/min_ratio_fine');
        expect(r.rule!.unit, 'ppm');
        expect(r.target, isNull);
      }
      expect(
        rows.singleWhere((r) => r.name == '$p/max_ratio').hasEditor,
        isFalse,
      );
    }
  });

  test('schedulers and ADIOS are limited to supported whole disks', () {
    for (final base in [
      '/sys/block/sdb',
      '/sys/block/mmcblk0',
      '/sys/devices/virtual/block/loop11',
    ]) {
      final r = catalog.rules.singleWhere(
        (r) => r.matches('$base/queue/iosched/lat_target_discard'),
      );
      expect(r.accepts('8000000000'), isTrue);
      expect(r.accepts('16000000001'), isFalse);
      expect(r.matches('${base}p1/queue/iosched/lat_target_discard'), isFalse);
    }
    for (final bad in ['sda1', 'mmcblk0boot0', 'loop0', 'dm-0', 'zram0']) {
      expect(
        catalog.rules.any((r) => r.matches('/sys/block/$bad/queue/scheduler')),
        isFalse,
      );
    }
  });

  for (final vi in [true, false]) {
    testWidgets(
      'only advertised disk schedulers appear and selection reloads vi=$vi',
      (tester) async {
        tester.view.devicePixelRatio = 1;
        tester.view.physicalSize = const Size(320, 690);
        addTearDown(tester.view.reset);
        const channel = MethodChannel('dev.doracore.scx/control');
        const path = '/sys/devices/virtual/block/loop0/queue/scheduler';
        final c = ChannelConsole()
          ..vi = vi
          ..root = true
          ..fixture = '644\t$path';
        addTearDown(c.dispose);
        final bridge =
            TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger;
        final calls = <List<String>>[];
        bridge.setMockMethodCallHandler(channel, (call) async {
          final args = List<String>.from(call.arguments['args'] as List);
          calls.add(args);
          if (args.first == 'write') {
            c.fixture =
                '644\t/sys/devices/virtual/block/loop0/queue/iosched/read_lat_nsec';
            return {
              'error': '',
              'data': {'DC_STATUS': 'ok', 'DC_VALUE': 'kyber'},
            };
          }
          return {
            'error': '',
            'data': {
              'DC_STATUS': 'ok',
              'DC_VALUE': 'none',
              'DC_ACTIVE': 'none',
              'DC_SCHEDULERS': '[none] kyber future',
              'DC_DISKSEQ': '42',
            },
          };
        });
        addTearDown(() => bridge.setMockMethodCallHandler(channel, null));
        await tester.pumpWidget(
          MaterialApp(theme: toolkitTheme(vi), home: KernelExplorer(c)),
        );
        await tester.pumpAndSettle();
        await tester.tap(find.text(path));
        await tester.pumpAndSettle();
        expect(find.text('bfq'), findsNothing);
        expect(find.text('future'), findsNothing);
        await tester.tap(find.text('kyber'));
        await tester.pumpAndSettle();
        await tester.ensureVisible(find.text('apply'));
        await tester.tap(find.text('apply'));
        await tester.pumpAndSettle();
        expect(calls, [
          ['read', path],
        ]);
        await tester.tap(find.text('apply').last);
        await tester.pumpAndSettle();
        expect(calls.last, [
          'write',
          path,
          'kyber',
          'none',
          'diskseq=42:$path',
        ]);
        expect(find.textContaining('/iosched/read_lat_nsec'), findsOneWidget);
        expect(tester.takeException(), isNull);
      },
    );
  }
  testWidgets(
    'an active scheduler locks queue depth even when it exceeds the input range',
    (tester) async {
      const path = '/sys/devices/virtual/block/loop0/queue/nr_requests';
      const channel = MethodChannel('dev.doracore.scx/control');
      final c = ChannelConsole()
        ..root = true
        ..fixture = '644\t$path';
      addTearDown(c.dispose);
      final bridge =
          TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger;
      bridge.setMockMethodCallHandler(
        channel,
        (call) async => {
          'error': '',
          'data': {
            'DC_STATUS': 'ok',
            'DC_VALUE': '256',
            'DC_DISKSEQ': '17',
            'DC_ACTIVE': 'mq-deadline',
            'DC_SCHEDULERS': 'none [mq-deadline]',
          },
        },
      );
      addTearDown(() => bridge.setMockMethodCallHandler(channel, null));
      await tester.pumpWidget(MaterialApp(home: KernelExplorer(c)));
      await tester.pumpAndSettle();
      await tester.tap(find.text(path));
      await tester.pumpAndSettle();
      expect(find.textContaining('mq-deadline ·'), findsOneWidget);
      expect(find.text('apply'), findsNothing);
    },
  );

  for (final fail in [false, true]) {
    testWidgets(
      'refresh after sheet dismissal during a scheduler switch fail=$fail',
      (tester) async {
        const path = '/sys/devices/virtual/block/loop0/queue/scheduler';
        const channel = MethodChannel('dev.doracore.scx/control');
        final c = ChannelConsole()
          ..root = true
          ..fixture = '644\t$path';
        addTearDown(c.dispose);
        final pending = Completer<void>();
        final bridge =
            TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger;
        bridge.setMockMethodCallHandler(channel, (call) async {
          if (call.arguments['args'].first == 'write') {
            await pending.future;
            c.fixture = '644\t/sys/devices/virtual/block/loop0/queue/iostats';
            return {
              'error': fail ? 'write' : '',
              'data': {'DC_STATUS': 'ok', 'DC_VALUE': 'bfq'},
            };
          }
          return {
            'error': '',
            'data': {
              'DC_STATUS': 'ok',
              'DC_VALUE': 'none',
              'DC_DISKSEQ': '18',
              'DC_ACTIVE': 'none',
              'DC_SCHEDULERS': '[none] bfq',
            },
          };
        });
        addTearDown(() => bridge.setMockMethodCallHandler(channel, null));
        await tester.pumpWidget(MaterialApp(home: KernelExplorer(c)));
        await tester.pumpAndSettle();
        await tester.tap(find.text(path));
        await tester.pumpAndSettle();
        await tester.tap(find.text('bfq'));
        await tester.pumpAndSettle();
        await tester.tap(find.text('apply'));
        await tester.pumpAndSettle();
        await tester.tap(find.text('apply').last);
        await tester.pump();
        await tester.pump(const Duration(milliseconds: 600));
        await tester.pump();
        await tester.binding.handlePopRoute();
        await tester.pump();
        await tester.pump(const Duration(milliseconds: 600));
        await tester.pump();
        expect(find.byType(BottomSheet), findsNothing);
        pending.complete();
        await tester.pumpAndSettle();
        expect(find.textContaining('/queue/iostats'), findsOneWidget);
        expect(tester.takeException(), isNull);
      },
    );
  }

  testWidgets(
    'BDI confirmation writes the fine sibling with the observed disk sequence',
    (tester) async {
      const channel = MethodChannel('dev.doracore.scx/control');
      const p = '/sys/devices/virtual/bdi/7:0';
      const fine = '$p/min_ratio_fine';
      final c = ChannelConsole()
        ..root = true
        ..fixture = '644\t$p/min_bytes\n644\t$fine';
      addTearDown(c.dispose);
      final calls = <List<String>>[];
      final bridge =
          TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger;
      bridge.setMockMethodCallHandler(channel, (call) async {
        final args = List<String>.from(call.arguments['args'] as List);
        calls.add(args);
        return {
          'error': '',
          'data': {
            'DC_STATUS': 'ok',
            'DC_VALUE': args.first == 'read' ? '0' : '100',
            'DC_DISKSEQ': '19',
          },
        };
      });
      addTearDown(() => bridge.setMockMethodCallHandler(channel, null));
      await tester.pumpWidget(MaterialApp(home: KernelExplorer(c)));
      await tester.pumpAndSettle();
      await tester.tap(find.byKey(const Key('tab-sys')));
      await tester.pumpAndSettle();
      await tester.tap(find.text('min_bytes → min_ratio_fine'));
      await tester.pumpAndSettle();
      expect(find.textContaining('10.000 ppm'), findsOneWidget);
      await tester.enterText(find.byType(TextField).last, '100');
      await tester.pumpAndSettle();
      await tester.tap(find.text('apply'));
      await tester.pumpAndSettle();
      expect(calls, [
        ['read', fine],
      ]);
      await tester.tap(find.text('apply').last);
      await tester.pumpAndSettle();
      expect(calls.last, ['write', fine, '100', '0', 'diskseq=19:$fine']);
    },
  );
  test('device power nodes need the matching kernel siblings', () {
    const dev = '/sys/devices/platform/sample';
    final data = KernelIndex.parseLive((
      Dataset.sys,
      [
        '$dev/uevent',
        '$dev/power/wakeup_count',
        '$dev/power/wakeup',
        '$dev/audio/uevent',
        '$dev/audio/dapm_widget',
        '$dev/audio/pmdown_time',
        '$dev/other/uevent',
        '$dev/other/power/wakeup',
        '$dev/other/pmdown_time',
        '$dev/ghost/power/wakeup_count',
        '$dev/ghost/power/wakeup',
        '$dev/ghost/dapm_widget',
        '$dev/ghost/pmdown_time',
        '/sys/devices/virtual/workqueue/q/per_cpu',
        '/sys/devices/virtual/workqueue/q/cpumask',
      ].map((p) => '644\t$p').join('\n'),
      catalog.rules,
    ));
    expect(
      data.where((e) => e.hasEditor).map((e) => e.name),
      unorderedEquals(['$dev/power/wakeup', '$dev/audio/pmdown_time']),
    );
    expect(
      data.singleWhere((e) => e.rule?.audioDelay == true).powerDevice,
      'audio',
    );
    expect(
      data.singleWhere((e) => e.rule?.wakeup == true).powerDevice,
      'sample',
    );
  });

  for (final vi in [true, false]) {
    for (final protect in [true, false]) {
      testWidgets('wakeup switch and protected keys vi=$vi protected=$protect', (
        tester,
      ) async {
        final path =
            '/sys/devices/platform/${protect ? "soc:gpio_keys" : "device0"}/power/wakeup';
        final c = await openNode(tester, path, 'enabled', vi);
        if (protect) {
          expect(find.byType(SwitchListTile), findsNothing);
          expect(
            find.textContaining(vi ? 'phím và báo thức' : 'keys and alarms'),
            findsOneWidget,
          );
          expect(find.text('apply'), findsNothing);
        } else {
          await tester.tap(find.byType(SwitchListTile));
          await tester.pumpAndSettle();
          await tester.ensureVisible(find.text('apply'));
          await tester.tap(find.text('apply'));
          await tester.pumpAndSettle();
          expect(
            find.textContaining(vi ? 'chậm thông báo' : 'delay notifications'),
            findsOneWidget,
          );
          expect(c.changes, isEmpty);
          await tester.tap(find.text('apply').last);
          await tester.pumpAndSettle();
          expect(c.changes.single, [path, 'disabled', 'enabled']);
        }
        expect(tester.takeException(), isNull);
      });
    }
    testWidgets('audio power-down shows playback scope vi=$vi', (tester) async {
      await openNode(
        tester,
        '/sys/devices/platform/audio/playback/pmdown_time',
        '5000',
        vi,
      );
      expect(find.textContaining(vi ? 'ghi âm' : 'Recording'), findsOneWidget);
      expect(tester.takeException(), isNull);
    });
  }
  for (final ordered in [true, false]) {
    testWidgets('workqueue rejects empty and disjoint masks ordered=$ordered', (
      tester,
    ) async {
      const channel = MethodChannel('dev.doracore.scx/control');
      const path = '/sys/devices/virtual/workqueue/nvme-wq/cpumask';
      final c = ChannelConsole()
        ..root = true
        ..fixture = '644\t$path';
      addTearDown(c.dispose);
      final calls = <List<String>>[];
      final bridge =
          TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger;
      bridge.setMockMethodCallHandler(channel, (call) async {
        final args = List<String>.from(call.arguments['args'] as List);
        calls.add(args);
        return {
          'error': '',
          'data': {
            'DC_STATUS': 'ok',
            'DC_CHOICES': '0,1,2,3',
            'DC_VALUE': '1',
            'DC_GLOBAL_MASK': '3',
            if (ordered) 'DC_ORDERED': '1',
          },
        };
      });
      addTearDown(() => bridge.setMockMethodCallHandler(channel, null));
      await tester.pumpWidget(MaterialApp(home: KernelExplorer(c)));
      await tester.pumpAndSettle();
      await tester.tap(find.text(path));
      await tester.pumpAndSettle();
      if (ordered) {
        expect(find.textContaining('tuần tự'), findsOneWidget);
        expect(find.text('apply'), findsNothing);
      } else {
        for (final bit in [0, 2, 1]) {
          await tester.tap(find.byKey(Key('mask-$bit')));
          await tester.pumpAndSettle();
          final button = tester.widget<FilledButton>(
            find.widgetWithText(FilledButton, 'apply').last,
          );
          expect(button.onPressed == null, bit != 1);
        }
        expect(
          find.textContaining('CPU trong giới hạn chung · 1'),
          findsOneWidget,
        );
      }
      expect(calls, [
        ['read', path],
      ]);
    });
  }
  for (final offline in [true, false]) {
    testWidgets(
      'workqueue original may be offline or disjoint offline=$offline',
      (tester) async {
        const channel = MethodChannel('dev.doracore.scx/control');
        const path = '/sys/devices/virtual/workqueue/nvme-wq/cpumask';
        final c = ChannelConsole()
          ..root = true
          ..fixture = '644\t$path';
        addTearDown(c.dispose);
        final calls = <List<String>>[];
        final bridge =
            TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger;
        final choices = offline ? '0,1,2' : '0,1,2,3';
        final old = offline ? 'f' : '3';
        final limit = offline ? '3' : 'c';
        final pin = 'work=$limit:$choices';
        bridge.setMockMethodCallHandler(channel, (call) async {
          final args = List<String>.from(call.arguments['args'] as List);
          calls.add(args);
          if (args.first == 'write') {
            return {'error': 'mask_changed', 'data': {}};
          }
          return {
            'error': '',
            'data': {
              'DC_STATUS': 'ok',
              'DC_CHOICES': choices,
              'DC_VALUE': old,
              'DC_GLOBAL_MASK': limit,
              'DC_PIN': pin,
            },
          };
        });
        addTearDown(() => bridge.setMockMethodCallHandler(channel, null));
        await tester.pumpWidget(MaterialApp(home: KernelExplorer(c)));
        await tester.pumpAndSettle();
        await tester.tap(find.text(path));
        await tester.pumpAndSettle();
        expect(find.textContaining('0x$old'), findsOneWidget);
        if (offline) {
          expect(find.byKey(const Key('mask-3')), findsNothing);
          expect(find.textContaining('CPU ngoại tuyến'), findsOneWidget);
        } else {
          expect(find.textContaining('không giao'), findsOneWidget);
          await tester.tap(find.byKey(const Key('mask-2')));
          await tester.pumpAndSettle();
        }
        await tester.ensureVisible(find.text('apply'));
        await tester.tap(find.text('apply'));
        await tester.pumpAndSettle();
        await tester.tap(find.text('apply').last);
        await tester.pumpAndSettle();
        expect(calls.last, ['write', path, '7', old, pin]);
        expect(find.text('Đọc lại'), findsOneWidget);
      },
    );
  }
  for (final vi in [true, false]) {
    for (final count in [null, '0']) {
      testWidgets('suspend check counter vi=$vi count=$count', (tester) async {
        const channel = MethodChannel('dev.doracore.scx/control');
        const path = '/sys/devices/platform/usb1/1-1/power/wakeup';
        final c = ChannelConsole()
          ..vi = vi
          ..root = true
          ..fixture = '644\t$path';
        addTearDown(c.dispose);
        final calls = <List<String>>[];
        final bridge =
            TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger;
        bridge.setMockMethodCallHandler(channel, (call) async {
          final args = List<String>.from(call.arguments['args'] as List);
          calls.add(args);
          if (args.first == 'write') {
            return {'error': 'changed_target', 'data': {}};
          }
          return {
            'error': '',
            'data': {
              'DC_STATUS': 'ok',
              'DC_VALUE': 'enabled',
              'DC_PIN': 'power=1:90:1:7',
              'DC_WAKE_COUNT': ?count,
            },
          };
        });
        addTearDown(() => bridge.setMockMethodCallHandler(channel, null));
        await tester.pumpWidget(MaterialApp(home: KernelExplorer(c)));
        await tester.pumpAndSettle();
        await tester.tap(find.text(path));
        await tester.pumpAndSettle();
        expect(
          find.textContaining(
            count == null
                ? (vi ? 'Không có số đếm' : 'count unavailable')
                : (vi ? 'trước khi ngủ · 0' : 'suspend checks · 0'),
          ),
          findsOneWidget,
        );
        await tester.tap(find.byType(SwitchListTile));
        await tester.pumpAndSettle();
        await tester.tap(find.text('apply'));
        await tester.pumpAndSettle();
        await tester.tap(find.text('apply').last);
        await tester.pumpAndSettle();
        expect(calls.last, [
          'write',
          path,
          'disabled',
          'enabled',
          'power=1:90:1:7',
        ]);
        expect(find.text(vi ? 'Quét lại' : 'Rescan'), findsOneWidget);
      });
    }
  }
  test('network settings limit the scope and keep valid defaults', () {
    for (final names in {
      'ipv4': ['arp_notify', 'arp_evict_nocarrier', 'force_igmp_version'],
      'ipv6': [
        'force_mld_version',
        'ndisc_notify',
        'ndisc_evict_nocarrier',
        'force_tllao',
        'router_solicitation_delay',
        'router_solicitations',
        'router_probe_interval',
        'dad_transmits',
      ],
    }.entries) {
      for (final leaf in names.value) {
        final base = '/proc/sys/net/${names.key}/conf';
        final rule = catalog.rules.singleWhere(
          (r) => r.matches('$base/default/$leaf'),
        );
        expect(rule.matches('$base/all/$leaf'), isFalse);
        expect(rule.matches('$base/lo/$leaf'), isTrue);
        expect(rule.matches('$base/lo/extra/$leaf'), isFalse);
        expect(rule.matches('$base/very_long_interface_name/$leaf'), isFalse);
        if (leaf == 'router_solicitations') {
          expect(rule.accepts('-1'), isTrue);
          expect(rule.accepts('0'), isFalse);
        }
        if (leaf == 'router_probe_interval') {
          expect(rule.accepts('59'), isFalse);
        }
        if (leaf == 'dad_transmits') expect(rule.accepts('0'), isFalse);
      }
    }
  });

  for (final vi in [true, false]) {
    for (final defaults in [true, false]) {
      testWidgets(
        'shared policy survives confirmation vi=$vi defaults=$defaults',
        (tester) async {
          tester.view.devicePixelRatio = 1;
          tester.view.physicalSize = const Size(320, 690);
          addTearDown(tester.view.reset);
          const channel = MethodChannel('dev.doracore.scx/control');
          final scope = defaults ? 'default' : 'wlan0';
          final leaf = defaults ? 'ndisc_evict_nocarrier' : 'force_mld_version';
          final path = '/proc/sys/net/ipv6/conf/$scope/$leaf';
          final c = ChannelConsole()
            ..root = true
            ..vi = vi
            ..fixture = '644\t$path';
          addTearDown(c.dispose);
          final calls = <List<String>>[];
          final pin = 'conf=${defaults ? "default" : "17"}:1';
          final bridge =
              TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger;
          bridge.setMockMethodCallHandler(channel, (call) async {
            final args = List<String>.from(call.arguments['args'] as List);
            calls.add(args);
            if (args.first == 'write') {
              return {
                'error': defaults ? 'changed_target' : 'conf_unverified',
                'data': {},
              };
            }
            return {
              'error': '',
              'data': {
                'DC_STATUS': 'ok',
                'DC_VALUE': defaults ? '1' : '0',
                'DC_CONF_ALL': '1',
                'DC_PIN': pin,
                if (!defaults) 'DC_IFINDEX': '17',
              },
            };
          });
          addTearDown(() => bridge.setMockMethodCallHandler(channel, null));
          await tester.pumpWidget(
            MaterialApp(theme: toolkitTheme(vi), home: KernelExplorer(c)),
          );
          await tester.pumpAndSettle();
          await tester.tap(find.text(path));
          await tester.pumpAndSettle();
          expect(find.text('conf/all'), findsOneWidget);
          expect(
            find.textContaining(
              defaults
                  ? (vi ? 'cả hai' : 'both settings')
                  : (vi ? 'được ưu tiên' : 'takes precedence'),
            ),
            findsOneWidget,
          );
          final choice = find
              .text(defaults ? (vi ? 'Tắt' : 'Off') : 'MLDv2')
              .last;
          await tester.ensureVisible(choice);
          await tester.pumpAndSettle();
          await tester.tap(choice);
          await tester.pumpAndSettle();
          await tester.ensureVisible(find.text('apply'));
          await tester.pumpAndSettle();
          await tester.tap(find.text('apply'));
          await tester.pumpAndSettle();
          expect(calls, [
            ['read', path],
          ]);
          expect(find.textContaining('conf/all ·'), findsOneWidget);
          final submit = find.text('apply').last;
          await tester.ensureVisible(submit);
          await tester.pumpAndSettle();
          await tester.tap(submit);
          await tester.pumpAndSettle();
          expect(calls.last, [
            'write',
            path,
            defaults ? '0' : '2',
            defaults ? '1' : '0',
            pin,
          ]);
          expect(find.text(vi ? 'Quét lại' : 'Rescan'), findsOneWidget);
          expect(
            find.textContaining(
              vi ? 'có thể đã được áp dụng' : 'may have applied',
            ),
            defaults ? findsNothing : findsOneWidget,
          );
          expect(tester.takeException(), isNull);
        },
      );
    }
  }

  testWidgets(
    'a combined policy with no verified global value cannot be edited',
    (tester) async {
      const path = '/proc/sys/net/ipv4/conf/eth0/arp_notify';
      final c = await openNode(tester, path, '0', true);
      expect(find.text('apply'), findsNothing);
      expect(find.text('Đọc lại'), findsOneWidget);
      expect(c.changes, isEmpty);
    },
  );
  testWidgets('unrecognized MLD version stays numeric and read only', (
    tester,
  ) async {
    const channel = MethodChannel('dev.doracore.scx/control');
    const path = '/proc/sys/net/ipv6/conf/conf/force_mld_version';
    final c = ChannelConsole()
      ..root = true
      ..fixture = '644\t$path';
    addTearDown(c.dispose);
    final bridge =
        TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger;
    bridge.setMockMethodCallHandler(channel, (call) async {
      expect(call.arguments['args'], ['read', path]);
      return {
        'error': '',
        'data': {
          'DC_STATUS': 'ok',
          'DC_VALUE': '3',
          'DC_CONF_ALL': '0',
          'DC_IFINDEX': '23',
          'DC_PIN': 'conf=23:0',
        },
      };
    });
    addTearDown(() => bridge.setMockMethodCallHandler(channel, null));
    await tester.pumpWidget(MaterialApp(home: KernelExplorer(c)));
    await tester.pumpAndSettle();
    await tester.tap(find.text(path));
    await tester.pumpAndSettle();
    expect(find.text('3'), findsOneWidget);
    expect(find.textContaining('MLDv3'), findsNothing);
    expect(find.text('apply'), findsNothing);
  });

  test('QEMU editors match the complete controls scan by path and mode', () {
    final rows = catalog.datasets[Dataset.qemu]!;
    final scan = File('assets/qemu-controls.tsv').readAsLinesSync();
    expect(
      rows
          .where((e) => e.rule != null && e.linkedPath == null)
          .map((e) => '${e.tag}\t${e.name}')
          .toSet(),
      scan.toSet(),
    );
    final links = rows.where((e) => e.preciseRatio != null);
    expect(links.length, 128);
    for (final row in links) {
      expect(scan, contains('${row.tag}\t${row.controlPath}'));
      expect(row.alias, isNull);
    }
    final delays = rows.where((e) => e.name.endsWith('/autosuspend_delay_ms'));
    expect(delays.length, 209);
    expect(delays.where((e) => e.hasEditor).length, 1);
  });

  test('vector rules validate each field and canonical separators', () {
    ControlRule findRule(String name) =>
        catalog.rules.singleWhere((r) => r.path.endsWith('/$name'));
    final sizes = findRule('tcp_wmem');
    expect(sizes.accepts('4096 16384 4194304'), true);
    for (final bad in [
      '4096 65536',
      '4096 131072 65536',
      '4096  65536 131072',
      '4096 65536 999999999',
      '4096 65536 131072 1',
      '4096 65536 +131072',
    ]) {
      expect(sizes.accepts(bad), false, reason: bad);
    }
    final ratios = findRule('cpu_ratios');
    expect(ratios.accepts('10 20 MAX/2 MAX/1'), true);
    expect(ratios.accepts('10 20 MAX/3 MAX/1'), false);
    expect(ratios.accepts('10 20 40 0'), false);
    final intervals = findRule('eval_intervals');
    expect(intervals.accepts('2000 1000 1000 1000'), true);
    expect(intervals.accepts('2000 1000 1000 49'), false);
  });

  test('device and cache families stay within path and leaf bounds', () {
    final accepted = [
      '/sys/kernel/slab/kmalloc-512/min_partial',
      '/sys/kernel/slab/TCPv6/cpu_partial',
      '/sys/devices/platform/123.foo/power/control',
      '/sys/devices/platform/Fixed MDIO bus.0/power/async',
      '/sys/devices/virtual/bdi/7:2/read_ahead_kb',
      '/sys/devices/virtual/block/loop4/queue/iostats',
    ];
    final rejected = [
      '/sys/kernel/slab/example/other/min_partial',
      '/sys/kernel/slab/example/validate',
      '/sys/devices/platform/../power/control',
      '/sys/devices/virtual/bdi/foo/read_ahead_kb',
      '/sys/devices/virtual/block/loopz/queue/iostats',
      '/sys/devices/platform/foo/power/other',
    ];
    final rows = KernelIndex.parseLive((
      Dataset.controls,
      [...accepted, ...rejected].map((p) => '644\t$p').join('\n'),
      catalog.rules,
    ));
    expect(
      rows.where((r) => r.rule != null).map((r) => r.name),
      unorderedEquals(accepted),
    );
  });

  test('write permission alone never grants an editor', () {
    final rows = KernelIndex.parseLive((
      Dataset.sys,
      '644\t/sys/devices/system/cpu/cpufreq/policy12/walt/pl\n666\t/sys/devices/system/cpu/cpufreq/policy1a/walt/pl\n444\t/sys/kernel/mm/uksm/run',
      catalog.rules,
    ));
    expect(rows.where((e) => e.writable).length, 2);
    expect(
      rows.where((e) => e.rule != null && e.writable).single.name,
      contains('policy12/'),
    );
    expect(
      KernelIndex.parseLive((
        Dataset.modules,
        'module1\t250\t3',
        catalog.rules,
      )).single.name,
      'module1',
    );
    expect(
      KernelIndex.parseLive((
        Dataset.config,
        'CONFIG_A=y',
        catalog.rules,
      )).single.tag,
      'y',
    );
  });

  Future<Demo> mount(WidgetTester tester, {bool connected = false}) async {
    final c = Demo()..root = connected;
    await tester.pumpWidget(MaterialApp(home: KernelExplorer(c)));
    await tester.pumpAndSettle();
    addTearDown(c.dispose);
    return c;
  }

  testWidgets('permissions and editors are separate in the QEMU snapshot', (
    tester,
  ) async {
    final c = await mount(tester);
    await tester.tap(find.byKey(const Key('qemu-read-only')));
    await tester.pumpAndSettle();
    final rows = catalog.datasets[Dataset.qemu]!;
    final writable = rows.where((r) => r.writable).length;
    final editable = rows.where((r) => r.hasEditor).length;
    expect(editable, 2383);
    expect(writable, greaterThan(editable));
    for (final pair in {
      'write-bit': writable,
      'has-editor': editable,
      'actions': 546,
      'metadata': 3178,
    }.entries) {
      await tester.tap(find.byKey(Key(pair.key)));
      await tester.pumpAndSettle();
      expect(find.text('${pair.value} / ${rows.length}'), findsOneWidget);
    }
    await tester.tap(find.byKey(const Key('tab-controls')));
    await tester.pumpAndSettle();
    expect(
      find.text('${catalog.rules.length} / ${catalog.rules.length}'),
      findsOneWidget,
    );
    expect(c.changes, isEmpty);
  });

  test('read-ahead policies permit restoring the kernel 8 MiB setting', () {
    final rules = catalog.rules
        .where((r) => r.path.endsWith('/read_ahead_kb'))
        .toList();
    expect(rules.length, 7);
    for (final rule in rules) {
      expect(rule.accepts('4096'), true);
      expect(rule.accepts('8192'), true);
      expect(rule.accepts('8193'), false);
    }
    for (final disk in ['dm-24', 'zram0']) {
      expect(
        rules
            .where(
              (r) => r.matches(
                '/sys/devices/virtual/block/$disk/queue/read_ahead_kb',
              ),
            )
            .length,
        1,
      );
    }
  });

  for (final vi in [true, false]) {
    testWidgets(
      'F2FS reclaim is explained as a command and cannot be executed vi=$vi',
      (tester) async {
        final c = Demo()..vi = vi;
        addTearDown(c.dispose);
        await tester.pumpWidget(MaterialApp(home: KernelExplorer(c)));
        await tester.pumpAndSettle();
        await tester.tap(find.byKey(const Key('qemu-read-only')));
        await tester.pumpAndSettle();
        await tester.tap(find.byKey(const Key('metadata')));
        await tester.enterText(find.byType(TextField), 'reclaim_caches_kb');
        await tester.pumpAndSettle(const Duration(milliseconds: 250));
        expect(find.text('1 / 17779'), findsOneWidget);
        await tester.tap(find.text('/sys/fs/f2fs/tuning/reclaim_caches_kb'));
        await tester.pumpAndSettle();
        expect(
          find.textContaining(vi ? 'trả về số tệp' : 'returns a file count'),
          findsOneWidget,
        );
        expect(find.text('apply'), findsNothing);
        expect(c.actions, isEmpty);
        expect(c.changes, isEmpty);
      },
    );
  }

  testWidgets('unsupported groups filter only metadata and cannot write', (
    tester,
  ) async {
    tester.view.devicePixelRatio = 1;
    tester.view.physicalSize = const Size(320, 740);
    addTearDown(tester.view.reset);
    final c = await mount(tester);
    await tester.tap(find.byKey(const Key('qemu-read-only')));
    await tester.pumpAndSettle();
    await tester.tap(find.byKey(const Key('metadata')));
    await tester.pumpAndSettle();
    await tester.tap(find.byKey(const Key('metadata-group')));
    await tester.pumpAndSettle();
    await tester.tap(find.text('Sysctl mạng  ·  1425'));
    await tester.pumpAndSettle();
    expect(find.text('1425 / 17779'), findsOneWidget);
    await tester.tap(find.byKey(const Key('has-editor')));
    await tester.pumpAndSettle();
    expect(find.text('2383 / 17779'), findsOneWidget);
    expect(find.byKey(const Key('metadata-group')), findsNothing);
    expect(c.changes, isEmpty);
    expect(tester.takeException(), isNull);
  });

  testWidgets(
    'editor group counts respect search and reset when filters change',
    (tester) async {
      final c = await mount(tester);
      await tester.tap(find.byKey(const Key('qemu-read-only')));
      await tester.pumpAndSettle();
      await tester.tap(find.byKey(const Key('has-editor')));
      await tester.enterText(find.byType(TextField), 'byte_queue_limits');
      await tester.pumpAndSettle(const Duration(milliseconds: 250));
      await tester.tap(find.byKey(const Key('control-group')));
      await tester.pumpAndSettle();
      await tester.tap(find.text('network  ·  39'));
      await tester.pumpAndSettle();
      expect(find.text('39 / 17779'), findsOneWidget);
      await tester.tap(find.byKey(const Key('metadata')));
      await tester.pumpAndSettle();
      expect(find.text('13 / 17779'), findsOneWidget);
      expect(find.byKey(const Key('control-group')), findsNothing);
      expect(c.changes, isEmpty);
    },
  );

  testWidgets(
    'search retains both kinds of editor when switching groups on a narrow screen',
    (tester) async {
      tester.view.devicePixelRatio = 1;
      tester.view.physicalSize = const Size(320, 740);
      addTearDown(tester.view.reset);
      final c = await mount(tester);
      await tester.tap(find.byKey(const Key('qemu-read-only')));
      await tester.pumpAndSettle();
      await tester.tap(find.byKey(const Key('has-editor')));
      await tester.enterText(find.byType(TextField), '/proc/sys/vm/');
      await tester.pumpAndSettle(const Duration(milliseconds: 250));
      expect(find.text('25 / 17779'), findsOneWidget);
      for (final pair in {
        'Bộ nhớ  ·  19': 19,
        'system  ·  6': 6,
        'Tất cả': 25,
      }.entries) {
        await tester.tap(find.byKey(const Key('control-group')));
        await tester.pumpAndSettle();
        await tester.tap(find.text(pair.key));
        await tester.pumpAndSettle();
        expect(find.text('${pair.value} / 17779'), findsOneWidget);
        expect(find.text('/proc/sys/vm/'), findsOneWidget);
        expect(tester.takeException(), isNull);
      }
      expect(c.changes, isEmpty);
    },
  );

  testWidgets('QEMU snapshot is independent of root and always read-only', (
    tester,
  ) async {
    final c = await mount(tester);
    await tester.tap(find.byKey(const Key('qemu-read-only')));
    await tester.pumpAndSettle();
    final rows = catalog.datasets[Dataset.qemu]!;
    expect(rows.length, greaterThan(15000));
    expect(
      rows.where((r) => r.rule != null && r.writable).length,
      greaterThan(1200),
    );
    expect(find.textContaining('DoraCore 6.6.166'), findsOneWidget);
    for (final option in [
      Dataset.controls,
      Dataset.sys,
      Dataset.sysctl,
      Dataset.built,
      Dataset.qemu,
    ]) {
      final bounds = tester.getRect(find.byKey(Key('tab-${option.name}')));
      expect(bounds.left, greaterThanOrEqualTo(16));
      expect(
        bounds.right,
        lessThanOrEqualTo(
          tester.view.physicalSize.width / tester.view.devicePixelRatio - 16,
        ),
      );
    }
    await tester.enterText(find.byType(TextField), 'sched_burst_smoothness');
    await tester.pumpAndSettle(const Duration(milliseconds: 250));
    expect(find.text('1 / ${rows.length}'), findsOneWidget);
    await tester.tap(find.textContaining('Làm mượt').first);
    await tester.pumpAndSettle();
    expect(find.textContaining('Ảnh chụp QEMU'), findsOneWidget);
    expect(c.changes, isEmpty);
    expect(find.text('apply'), findsNothing);
    final export = jsonDecode(
      utf8.decode(
        encodeReport((
          dataset: Dataset.qemu,
          device: false,
          revision: catalog.revision,
          total: rows.length,
          rows: rows.take(1).toList(),
          partial: false,
        )),
      ),
    );
    expect(export['origin'], 'qemu');
    expect(export['columns'], ['path', 'mode']);
  });
  testWidgets('search templates on narrow screen without su', (tester) async {
    tester.view.devicePixelRatio = 1;
    tester.view.physicalSize = const Size(320, 700);
    addTearDown(tester.view.reset);
    final c = await mount(tester);
    for (final option in [
      Dataset.controls,
      Dataset.sys,
      Dataset.sysctl,
      Dataset.built,
      Dataset.qemu,
    ]) {
      final bounds = tester.getRect(find.byKey(Key('tab-${option.name}')));
      expect(bounds.left, greaterThanOrEqualTo(16));
      expect(
        bounds.right,
        lessThanOrEqualTo(
          tester.view.physicalSize.width / tester.view.devicePixelRatio - 16,
        ),
      );
    }
    await tester.enterText(find.byType(TextField), 'sched_burst_smoothness');
    await tester.pumpAndSettle(const Duration(milliseconds: 250));
    expect(find.text('1 / ${catalog.rules.length}'), findsOneWidget);
    await tester.tap(find.textContaining('Làm mượt').first);
    await tester.pumpAndSettle();
    expect(find.textContaining('kernel/sched/bore.c'), findsOneWidget);
    expect(c.changes, isEmpty);
  });
  test(
    'WALT vectors accept independent zeroes, full precision and strict width',
    () {
      ControlRule rule(String name) =>
          catalog.rules.firstWhere((r) => r.path.endsWith('/$name'));
      final times = rule('sched_coloc_busy_hyst_cpu_ns');
      expect(times.accepts(List.filled(8, '1000000000').join(' ')), true);
      expect(times.accepts('0 2 3 4 5 6 7 8'), true);
      for (final bad in [
        '0 0 0 0 0 0 0',
        '0 0 0 0 0 0 0 1000000001',
        '00 0 0 0 0 0 0 0',
        '0  1 2 3 4 5 6 7',
      ]) {
        expect(times.accepts(bad), false);
      }
      expect(rule('sched_lrpb_active_ms').accepts('8 0 16'), true);
      expect(rule('sched_lrpb_active_ms').accepts('9 0 16'), false);
      expect(rule('load_sync_settings').accepts('512 90 80'), true);
      expect(rule('load_sync_settings').accepts('512 101 90'), false);
      expect(rule('sched_idle_enough_clust').accepts('60 0 12'), true);
    },
  );
  for (final entry in {
    '/proc/sys/walt/sched_idle_enough_clust': ('30 30 30', 'Cụm 1', '30 0 30'),
    '/proc/sys/walt/sched_lrpb_active_ms': (
      '7 11 15',
      'Cửa sổ 12 ms',
      '7 0 15',
    ),
    '/sys/devices/system/cpu/cpu4/core_ctl/busy_down_thres': (
      '40 30 20',
      '2 nhân hoạt động',
      '40 0 20',
    ),
  }.entries) {
    testWidgets('preserve the other fields when editing ${entry.key}', (
      tester,
    ) async {
      tester.view.devicePixelRatio = 1;
      tester.view.physicalSize = const Size(360, 840);
      addTearDown(tester.view.reset);
      final c = Demo()..root = true;
      addTearDown(c.dispose);
      c.readings[entry.key] = entry.value.$1;
      c.results[Dataset.controls] = Future.value(
        ScanResult(
          KernelIndex.parseLive((
            Dataset.controls,
            '644\t${entry.key}',
            catalog.rules,
          )),
          false,
        ),
      );
      await tester.pumpWidget(MaterialApp(home: KernelExplorer(c)));
      await tester.pumpAndSettle();
      await tester.tap(find.text(entry.key));
      await tester.pumpAndSettle();
      expect(find.text(entry.value.$2), findsOneWidget);
      await tester.enterText(find.byKey(const Key('vector-1')), '0');
      await tester.pumpAndSettle();
      await tester.ensureVisible(find.text('apply'));
      await tester.tap(find.text('apply'));
      await tester.pumpAndSettle();
      expect(c.changes, isEmpty);
      await tester.tap(find.text('apply').last);
      await tester.pumpAndSettle();
      expect(c.changes.single, [entry.key, entry.value.$3, entry.value.$1]);
    });
  }

  for (final vi in [true, false]) {
    for (final pipeline in [true, false]) {
      testWidgets('WALT window guidance vi=$vi pipeline=$pipeline', (
        tester,
      ) async {
        tester.view.devicePixelRatio = 1;
        tester.view.physicalSize = const Size(320, 720);
        addTearDown(tester.view.reset);
        final c = Demo()
          ..vi = vi
          ..root = true;
        addTearDown(c.dispose);
        final path = pipeline
            ? '/proc/sys/walt/sched_lrpb_active_ms'
            : '/proc/sys/walt/cluster1/cluster2/load_sync_settings';
        c.readings[path] = pipeline ? '7 11 15' : '0 0 0';
        c.results[Dataset.controls] = Future.value(
          ScanResult(
            KernelIndex.parseLive((
              Dataset.controls,
              '644\t$path',
              catalog.rules,
            )),
            false,
          ),
        );
        await tester.pumpWidget(MaterialApp(home: KernelExplorer(c)));
        await tester.pumpAndSettle();
        await tester.tap(find.text(path));
        await tester.pumpAndSettle();
        if (pipeline) {
          expect(
            find.textContaining(vi ? '0 để tắt' : '0 to disable'),
            findsOneWidget,
          );
          expect(
            find.text(vi ? 'Cửa sổ ≤8 ms' : 'Window ≤8 ms'),
            findsOneWidget,
          );
          expect(
            find.text(vi ? 'Cửa sổ ≥16 ms' : 'Window ≥16 ms'),
            findsOneWidget,
          );
        } else {
          expect(
            find.textContaining(vi ? 'ngắn hơn 16 ms' : 'shorter than 16 ms'),
            findsOneWidget,
          );
          expect(find.textContaining('60 FPS'), findsOneWidget);
        }
        expect(c.changes, isEmpty);
        expect(tester.takeException(), isNull);
      });
    }
  }

  testWidgets(
    'TCP buffer form blocks unordered sizes and confirms all three together',
    (tester) async {
      tester.view.devicePixelRatio = 1;
      tester.view.physicalSize = const Size(360, 840);
      addTearDown(tester.view.reset);
      final c = Demo()..root = true;
      addTearDown(c.dispose);
      const path = '/proc/sys/net/ipv4/tcp_rmem';
      c.results[Dataset.controls] = Future.value(
        ScanResult(
          KernelIndex.parseLive((
            Dataset.controls,
            '644\t$path',
            catalog.rules,
          )),
          false,
        ),
      );
      await tester.pumpWidget(MaterialApp(home: KernelExplorer(c)));
      await tester.pumpAndSettle();
      await tester.tap(find.text(path));
      await tester.pumpAndSettle();
      final field = find.byKey(const Key('vector-2'));
      await tester.enterText(field, '65536');
      await tester.pumpAndSettle();
      final apply = find.widgetWithText(FilledButton, 'apply');
      expect(tester.widget<FilledButton>(apply).onPressed, isNull);
      await tester.enterText(field, '4194304');
      await tester.pumpAndSettle();
      await tester.ensureVisible(apply);
      await tester.tap(apply);
      await tester.pumpAndSettle();
      expect(c.changes, isEmpty);
      await tester.tap(find.text('apply').last);
      await tester.pumpAndSettle();
      expect(c.changes.single, [
        path,
        '4096 131072 4194304',
        '4096 131072 6291456',
      ]);
      expect(tester.takeException(), isNull);
    },
  );
  for (final pair in {
    '/proc/sys/net/ipv4/neigh/default/interval_probe_time_ms':
        'nhiều giao diện mạng',
    '/proc/sys/net/ipv6/neigh/default/base_reachable_time_ms':
        'nhiều giao diện mạng',
    '/proc/sys/net/ipv4/neigh/wlan0/base_reachable_time_ms': 'ngừng kế thừa',
  }.entries) {
    testWidgets('neighbor warning for ${pair.key}', (tester) async {
      final c = Demo()..root = true;
      addTearDown(c.dispose);
      c.results[Dataset.controls] = Future.value(
        ScanResult(
          KernelIndex.parseLive((
            Dataset.controls,
            '644\t${pair.key}',
            catalog.rules,
          )),
          false,
        ),
      );
      await tester.pumpWidget(MaterialApp(home: KernelExplorer(c)));
      await tester.pumpAndSettle();
      await tester.tap(find.text(pair.key));
      await tester.pumpAndSettle();
      await tester.tap(find.text('15000'));
      await tester.pumpAndSettle();
      await tester.tap(find.text('apply'));
      await tester.pumpAndSettle();
      expect(find.textContaining(pair.value), findsOneWidget);
      expect(c.changes, isEmpty);
    });
  }

  const goodDelay = '/sys/devices/platform/serial/power/autosuspend_delay_ms';
  const badDelay = '/sys/devices/platform/other/power/autosuspend_delay_ms';
  const outside = '/sys/devices/platform/codec/power/autosuspend_delay_ms';
  const missing = '/sys/devices/platform/ghost/power/autosuspend_delay_ms';
  const legacy = '/proc/sys/net/ipv6/neigh/wlan0/retrans_time';

  test(
    'delay scan input has statuses but never values or duplicate entries',
    () {
      expect(DelayScan.parse('ready\t$goodDelay', true).partial, isTrue);
      for (final malformed in [
        '1000\t$goodDelay',
        'ready\t$goodDelay\t3',
        'ready\t$goodDelay\nready\t$goodDelay',
      ]) {
        expect(
          () => DelayScan.parse(malformed, false),
          throwsA(isA<ExploreFailure>()),
        );
      }
      expect(DelayScan.parse('', false).status, isEmpty);
    },
  );

  test(
    'neighbour links require the same family and interface and a writable sibling',
    () {
      for (final alt in [
        '444\t${legacy}_ms',
        '200\t${legacy}_ms',
        '644\t${legacy.replaceFirst('ipv6', 'ipv4')}_ms',
        '644\t${legacy.replaceFirst('wlan0', 'wlan1')}_ms',
      ]) {
        final rows = KernelIndex.parseLive((
          Dataset.sysctl,
          '644\t$legacy\n$alt',
          catalog.rules,
        ));
        expect(rows.singleWhere((r) => r.name == legacy).hasEditor, isFalse);
      }
      final qemu = catalog.datasets[Dataset.qemu]!;
      final peers = qemu.where((r) => r.neighborPeer != null);
      expect(peers.length, 84);
      for (final row in peers) {
        expect(row.alias, isNull);
        expect(row.target, isNull);
        expect(row.controlPath, startsWith(row.name));
        expect(row.rule!.matches(row.controlPath), isTrue);
      }
    },
  );

  testWidgets(
    'legacy timer opens the millisecond sibling and keeps its interface pin',
    (tester) async {
      const channel = MethodChannel('dev.doracore.scx/control');
      final c = ChannelConsole()
        ..root = true
        ..fixture = '644\t$legacy\n644\t${legacy}_ms';
      addTearDown(c.dispose);
      final calls = <List<String>>[];
      final bridge =
          TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger;
      bridge.setMockMethodCallHandler(channel, (call) async {
        final args = List<String>.from(call.arguments['args'] as List);
        calls.add(args);
        return {
          'error': '',
          'data': {
            'DC_STATUS': 'ok',
            'DC_IFINDEX': '17',
            'DC_VALUE': args.first == 'read' ? '1000' : '1200',
          },
        };
      });
      addTearDown(() => bridge.setMockMethodCallHandler(channel, null));
      await tester.pumpWidget(MaterialApp(home: KernelExplorer(c)));
      await tester.pumpAndSettle();
      await tester.tap(find.byKey(const Key('tab-sysctl')));
      await tester.pumpAndSettle();
      await tester.tap(find.text('retrans_time → retrans_time_ms'));
      await tester.pumpAndSettle();
      expect(find.textContaining('mili giây'), findsOneWidget);
      await tester.tap(find.text('1200'));
      await tester.pumpAndSettle();
      await tester.ensureVisible(find.text('apply'));
      await tester.tap(find.text('apply'));
      await tester.pumpAndSettle();
      expect(calls, [
        ['read', '${legacy}_ms'],
      ]);
      await tester.tap(find.text('apply').last);
      await tester.pumpAndSettle();
      expect(calls.last, [
        'write',
        '${legacy}_ms',
        '1200',
        '1000',
        'ifindex=17',
      ]);
    },
  );

  Future<Demo> openDelays(WidgetTester tester, bool vi) async {
    final c = Demo()
      ..root = true
      ..vi = vi;
    addTearDown(c.dispose);
    final raw = [
      for (final p in [goodDelay, badDelay, outside, missing]) ...[
        '644\t$p',
        if (p != missing) '644\t${p.split('/power/').first}/uevent',
      ],
    ].join('\n');
    c.results[Dataset.sys] = Future.value(
      ScanResult(
        KernelIndex.parseLive((Dataset.sys, raw, catalog.rules)),
        false,
      ),
    );
    await tester.pumpWidget(
      MaterialApp(theme: toolkitTheme(vi), home: KernelExplorer(c)),
    );
    await tester.pumpAndSettle();
    await tester.tap(find.byKey(const Key('tab-sys')));
    await tester.pumpAndSettle();
    await tester.tap(find.byKey(const Key('delay-filter')));
    await tester.pumpAndSettle();
    expect(c.delayScans, 0);
    expect(find.text('3 / 7'), findsOneWidget);
    return c;
  }

  for (final vi in [true, false]) {
    testWidgets(
      'opt-in check, filtered results, reload and partial coverage vi=$vi',
      (tester) async {
        tester.view.devicePixelRatio = 1;
        tester.view.physicalSize = const Size(320, 690);
        addTearDown(tester.view.reset);
        final c = await openDelays(tester, vi);
        c.delays = Future.value(
          const DelayScan({
            goodDelay: DelayStatus.ready,
            badDelay: DelayStatus.unavailable,
            outside: DelayStatus.outside,
            missing: DelayStatus.ready,
          }, false),
        );
        await tester.ensureVisible(find.byKey(const Key('check-delays')));
        await tester.pump();
        await tester.tap(find.byKey(const Key('check-delays')));
        await tester.pumpAndSettle();
        expect(c.delayScans, 1);
        expect(find.text('1 / 7'), findsOneWidget);
        expect(find.textContaining('3/3'), findsOneWidget);
        expect(find.text(missing), findsNothing);
        await tester.ensureVisible(find.byKey(const Key('delay-all')));
        await tester.pump();
        await tester.tap(find.byKey(const Key('delay-all')));
        await tester.pumpAndSettle();
        expect(find.text('3 / 7'), findsOneWidget);
        c.delays = Future.value(
          const DelayScan({outside: DelayStatus.outside}, true),
        );
        await tester.ensureVisible(find.byKey(const Key('check-delays')));
        await tester.pump();
        await tester.tap(find.byKey(const Key('check-delays')));
        await tester.pumpAndSettle();
        expect(find.textContaining('1/3'), findsOneWidget);
        expect(find.byKey(const Key('delay-ready')), findsNothing);
        expect(c.changes, isEmpty);
        expect(tester.takeException(), isNull);
      },
    );
  }

  for (final failed in [true, false]) {
    testWidgets(
      'a recheck ending outside the filter clears stale ready-only state failed=$failed',
      (tester) async {
        final c = await openDelays(tester, true);
        Future<void> click(String key) async {
          final target = find.byKey(Key(key));
          await tester.ensureVisible(target);
          await tester.pump();
          await tester.tap(target);
          await tester.pump();
        }

        c.delays = Future.value(
          const DelayScan({goodDelay: DelayStatus.ready}, true),
        );
        await click('check-delays');
        await tester.pumpAndSettle();
        expect(find.text('1 / 7'), findsOneWidget);
        final pending = Completer<DelayScan>();
        c.delays = pending.future;
        await click('check-delays');
        await click('write-bit');
        if (failed) {
          pending.completeError(const ExploreFailure('incomplete'));
        } else {
          pending.complete(
            const DelayScan({goodDelay: DelayStatus.unavailable}, true),
          );
        }
        await tester.pumpAndSettle();
        await click('delay-filter');
        await tester.pumpAndSettle();
        expect(find.text('3 / 7'), findsOneWidget);
        expect(find.byKey(const Key('delay-ready')), findsNothing);
        expect(c.changes, isEmpty);
      },
    );
  }
  for (final vi in [true, false]) {
    testWidgets('default neighbour limits explain inheritance vi=$vi', (
      tester,
    ) async {
      const path = '/proc/sys/net/ipv6/neigh/default/unres_qlen';
      final c = ChannelConsole()
        ..root = true
        ..vi = vi
        ..fixture = '644\t$path\n644\t${path}_bytes';
      addTearDown(c.dispose);
      const channel = MethodChannel('dev.doracore.scx/control');
      final bridge =
          TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger;
      bridge.setMockMethodCallHandler(channel, (call) async {
        expect(call.arguments['args'], ['read', '${path}_bytes']);
        return {
          'error': '',
          'data': {'DC_STATUS': 'ok', 'DC_VALUE': '212992'},
        };
      });
      addTearDown(() => bridge.setMockMethodCallHandler(channel, null));
      await tester.pumpWidget(MaterialApp(home: KernelExplorer(c)));
      await tester.pumpAndSettle();
      await tester.tap(find.byKey(const Key('tab-sysctl')));
      await tester.pumpAndSettle();
      await tester.tap(find.text('unres_qlen → unres_qlen_bytes'));
      await tester.pumpAndSettle();
      expect(
        find.textContaining(vi ? 'đang kế thừa' : 'interfaces that inherit'),
        findsOneWidget,
      );
    });
    testWidgets('no opt-in hint when missing device evidence vi=$vi', (
      tester,
    ) async {
      final c = ChannelConsole()
        ..root = true
        ..vi = vi
        ..fixture = '644\t$missing';
      addTearDown(c.dispose);
      await tester.pumpWidget(MaterialApp(home: KernelExplorer(c)));
      await tester.pumpAndSettle();
      await tester.tap(find.byKey(const Key('tab-sys')));
      await tester.pumpAndSettle();
      await tester.tap(find.text(missing));
      await tester.pumpAndSettle();
      expect(find.byKey(const Key('delay-filter')), findsNothing);
      expect(find.textContaining('uevent'), findsOneWidget);
    });
  }
  testWidgets('switching datasets invalidates pending autosuspend checks', (
    tester,
  ) async {
    final c = await openDelays(tester, true);
    final pending = Completer<DelayScan>();
    c.delays = pending.future;
    await tester.ensureVisible(find.byKey(const Key('check-delays')));
    await tester.pump();
    await tester.tap(find.byKey(const Key('check-delays')));
    await tester.pump();
    await tester.ensureVisible(find.byKey(const Key('tab-qemu')));
    await tester.pump();
    await tester.tap(find.byKey(const Key('tab-qemu')));
    await tester.pumpAndSettle();
    pending.complete(const DelayScan({goodDelay: DelayStatus.ready}, false));
    await tester.pumpAndSettle();
    expect(find.text('17779 / 17779'), findsOneWidget);
    expect(find.byKey(const Key('check-delays')), findsNothing);
    expect(c.changes, isEmpty);
  });
  testWidgets('sysfs describes the opt-in delay check', (tester) async {
    const path = '/sys/devices/platform/example/power/autosuspend_delay_ms';
    final c = Demo()..root = true;
    addTearDown(c.dispose);
    c.results[Dataset.controls] = Future.value(
      ScanResult(
        KernelIndex.parseLive((Dataset.controls, '644\t$path', catalog.rules)),
        false,
      ),
    );
    c.results[Dataset.sys] = Future.value(
      ScanResult(
        KernelIndex.parseLive((
          Dataset.sys,
          '644\t$path\n644\t/sys/devices/platform/example/uevent',
          catalog.rules,
        )),
        false,
      ),
    );
    await tester.pumpWidget(MaterialApp(home: KernelExplorer(c)));
    await tester.pumpAndSettle();
    expect(find.textContaining('Độ trễ tự ngủ'), findsOneWidget);
    await tester.tap(find.byKey(const Key('tab-sys')));
    await tester.pumpAndSettle();
    await tester.tap(find.text(path));
    await tester.pumpAndSettle();
    expect(
      find.textContaining('Chọn Tự ngủ rồi nhấn Kiểm tra'),
      findsOneWidget,
    );
    expect(find.text('apply'), findsNothing);
    expect(c.changes, isEmpty);
  });
  test('SLUB command names exclude paths outside the target cache', () {
    expect(
      SlabAction.forPath('/sys/kernel/slab/AF_VSOCK/shrink'),
      SlabAction.shrink,
    );
    expect(
      SlabAction.forPath('/sys/kernel/slab/kmalloc-512/validate'),
      SlabAction.validate,
    );
    for (final path in [
      '/sys/kernel/slab/../shrink',
      '/sys/kernel/slab/@/shrink',
      '/sys/kernel/slab/kmalloc-512/skip_kfence',
      '/sys/kernel/slab/sub/other/validate',
      '/sys/kernel/slab/a/shrink;echo',
    ]) {
      expect(SlabAction.forPath(path), isNull);
    }
    final rows = KernelIndex.parseLive((
      Dataset.sys,
      '200\t/sys/kernel/slab/kmalloc-512/shrink\n200\t/sys/kernel/mm/uksm/run',
      catalog.rules,
    ));
    expect(rows.every((row) => row.action == null && !row.hasEditor), true);
  });

  test('interface timers skip all and WALT validates complete CPU vectors', () {
    final timer = catalog.rules.singleWhere(
      (r) => r.path.endsWith('/router_solicitation_interval'),
    );
    for (final name in ['lo', 'default', 'wlan0']) {
      expect(
        timer.matches(
          '/proc/sys/net/ipv6/conf/$name/router_solicitation_interval',
        ),
        true,
      );
    }
    expect(
      timer.matches('/proc/sys/net/ipv6/conf/all/router_solicitation_interval'),
      false,
    );
    final rule = catalog.rules.singleWhere(
      (r) => r.path.endsWith('/sched_util_busy_hyst_cpu_util'),
    );
    expect(rule.accepts('15 15 15 15 15 15 15 15'), true);
    expect(rule.accepts('15 15 15 15 15 15 15'), false);
    expect(rule.accepts('15 15 15 15 15 15 15 1001'), false);
    final pairs = catalog.rules.singleWhere(
      (r) => r.path.endsWith('/sched_upmigrate'),
    );
    expect(pairs.accepts('90 75'), true);
    expect(pairs.accepts('90 0'), false);
  });

  const shrink = '/sys/kernel/slab/kmalloc-512/shrink';
  const validate = '/sys/kernel/slab/kmalloc-512/validate';
  Future<Demo> slabPage(WidgetTester tester) async {
    final c = await mount(tester, connected: true);
    c.results[Dataset.sys] = Future.value(
      ScanResult(
        KernelIndex.parseLive((
          Dataset.sys,
          '600\t$shrink\n600\t$validate',
          catalog.rules,
        )),
        false,
      ),
    );
    await tester.tap(find.byKey(const Key('tab-sys')));
    await tester.pumpAndSettle();
    return c;
  }

  testWidgets(
    'individual SLUB actions require probe and explicit confirmation',
    (tester) async {
      final c = await slabPage(tester);
      await tester.tap(find.text(shrink));
      await tester.pumpAndSettle();
      expect(c.actions, [(shrink, false)]);
      await tester.tap(find.text('Hủy'));
      await tester.pumpAndSettle();
      expect(c.actions, [(shrink, false)]);
      await tester.tap(find.text(shrink));
      await tester.pumpAndSettle();
      await tester.tap(find.text('apply'));
      await tester.pumpAndSettle();
      expect(c.actions, [(shrink, false), (shrink, false), (shrink, true)]);
      expect(find.textContaining('Kernel đã nhận lệnh'), findsOneWidget);
      expect(c.changes, isEmpty);
    },
  );
  testWidgets('blocked validation never offers a write', (tester) async {
    final c = await slabPage(tester);
    await tester.tap(find.text(validate));
    await tester.pumpAndSettle();
    expect(c.actions, [(validate, false)]);
    expect(find.textContaining('chưa bật gỡ lỗi SLUB'), findsOneWidget);
    expect(find.text('apply'), findsNothing);
  });
  testWidgets('switching source while probing cannot run a command', (
    tester,
  ) async {
    final c = await slabPage(tester);
    c.pendingProbe = Completer<void>();
    await tester.tap(find.text(shrink));
    await tester.pump();
    await tester.tap(find.byKey(const Key('tab-qemu')));
    c.pendingProbe!.complete();
    await tester.pumpAndSettle();
    expect(c.actions, [(shrink, false)]);
    expect(find.text('apply'), findsNothing);
    await tester.tap(find.byKey(const Key('actions')));
    await tester.pumpAndSettle();
    await tester.tap(find.text('Thu hồi slab trống').first);
    await tester.pumpAndSettle();
    expect(find.textContaining('Ảnh chụp QEMU'), findsOneWidget);
    expect(c.actions, [(shrink, false)]);
    expect(find.textContaining('/sys → Lệnh SLUB'), findsOneWidget);
  });
  testWidgets(
    'registered read-only controls still display their current value',
    (tester) async {
      const path = '/sys/kernel/mm/uksm/run';
      final c = Demo()..root = true;
      addTearDown(c.dispose);
      c.results[Dataset.controls] = Future.value(
        ScanResult(
          KernelIndex.parseLive((
            Dataset.controls,
            '444\t$path',
            catalog.rules,
          )),
          false,
        ),
      );
      await tester.pumpWidget(MaterialApp(home: KernelExplorer(c)));
      await tester.pumpAndSettle();
      await tester.tap(find.text(path));
      await tester.pumpAndSettle();
      expect(find.textContaining('Hiện tại  ·  1'), findsOneWidget);
      expect(find.text('apply'), findsNothing);
      expect(c.changes, isEmpty);
    },
  );

  for (final fault in ['ok', 'malformed', 'probe', 'action']) {
    testWidgets('native action order, cancellation and root loss with $fault', (
      tester,
    ) async {
      const channel = MethodChannel('dev.doracore.scx/control');
      final bridge =
          TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger;
      final c = ChannelConsole()
        ..root = true
        ..fixture = '600\t$shrink';
      addTearDown(c.dispose);
      final calls = <List<String>>[];
      bridge.setMockMethodCallHandler(channel, (call) async {
        expect(call.method, 'explore');
        final args = List<String>.from(call.arguments['args'] as List);
        calls.add(args);
        if (args.first == fault) return {'error': 'root', 'data': {}};
        return {
          'error': '',
          'data': {
            'DC_STATUS': 'ok',
            'DC_VALUE': args.first == 'probe' && fault != 'malformed'
                ? 'ready'
                : 'accepted',
          },
        };
      });
      addTearDown(() => bridge.setMockMethodCallHandler(channel, null));
      await tester.pumpWidget(MaterialApp(home: KernelExplorer(c)));
      await tester.pumpAndSettle();
      await tester.tap(find.byKey(const Key('tab-sys')));
      await tester.pumpAndSettle();
      await tester.tap(find.text(shrink));
      await tester.pumpAndSettle();
      expect(calls, [
        ['probe', shrink],
      ]);
      if (fault == 'probe' || fault == 'malformed') {
        expect(find.text('apply'), findsNothing);
      } else {
        await tester.tap(find.text('Hủy'));
        await tester.pumpAndSettle();
        expect(calls, [
          ['probe', shrink],
        ]);
        await tester.tap(find.text(shrink));
        await tester.pumpAndSettle();
        expect(calls, [
          ['probe', shrink],
          ['probe', shrink],
        ]);
        await tester.tap(find.text('apply'));
        await tester.pumpAndSettle();
        expect(calls, [
          ['probe', shrink],
          ['probe', shrink],
          ['action', shrink],
        ]);
      }
      await tester.tap(find.text('close'));
      await tester.pumpAndSettle();
      final disconnected = fault == 'probe' || fault == 'action';
      expect(c.root, !disconnected);
      expect(find.text(shrink), disconnected ? findsNothing : findsOneWidget);
      expect(tester.takeException(), isNull);
    });
  }

  testWidgets('requires confirmation, compares old value and reports drift', (
    tester,
  ) async {
    final c = await mount(tester, connected: true);
    c.stale = true;
    await tester.tap(find.textContaining('Làm mượt').first);
    await tester.pumpAndSettle();
    await tester.tap(find.text('2'));
    await tester.pumpAndSettle();
    await tester.tap(find.text('apply'));
    await tester.pumpAndSettle();
    expect(c.changes, isEmpty);
    await tester.tap(find.text('apply').last);
    await tester.pumpAndSettle();
    expect(c.changes.single, [
      '/proc/sys/kernel/sched_burst_smoothness',
      '2',
      '1',
    ]);
    expect(find.textContaining('Giá trị đã thay đổi'), findsOneWidget);
  });
  testWidgets(
    'opening live editor under Toolkit schedules native read after build',
    (tester) async {
      const channel = MethodChannel('dev.doracore.scx/control');
      final c = ChannelConsole();
      final bridge =
          TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger;
      final dictionary = File(
        'android/app/src/main/assets/toolkit.json',
      ).readAsStringSync();
      bridge.setMockMethodCallHandler(channel, (call) async {
        return switch (call.method) {
          'dictionary' => dictionary,
          'prefs' => {'vi': true, 'dark': true},
          'read' => {'info.mem': '4096 1024'},
          'explore' => {
            'error': '',
            'output': '',
            'data': {'DC_STATUS': 'ok', 'DC_VALUE': '1'},
          },
          _ => null,
        };
      });
      addTearDown(() => bridge.setMockMethodCallHandler(channel, null));
      await tester.pumpWidget(Toolkit(console: c));
      await tester.pumpAndSettle();
      c.root = true;
      await tester.tap(find.byKey(const Key('explore')));
      await tester.pumpAndSettle();
      await tester.tap(find.textContaining('Làm mượt').first);
      await tester.pumpAndSettle();
      expect(tester.takeException(), isNull);
      expect(find.textContaining('Hiện tại  ·  1'), findsOneWidget);
      await tester.pumpWidget(const SizedBox());
    },
  );

  for (final fail in [true, false]) {
    for (final late in [true, false]) {
      testWidgets('write feedback after back, failed=$fail disposed=$late', (
        tester,
      ) async {
        final c = await mount(tester, connected: true);
        final pending = c.pendingWrite = Completer<String>();
        final messages = <String>[];
        c.feedback = (title, message) => messages.add(message);
        await tester.tap(find.textContaining('Làm mượt').first);
        await tester.pumpAndSettle();
        await tester.tap(find.text('2'));
        await tester.pumpAndSettle();
        await tester.tap(find.text('apply'));
        await tester.pumpAndSettle();
        await tester.tap(find.text('apply').last);
        await tester.pump();
        await tester.pump(const Duration(milliseconds: 400));
        expect(c.changes, hasLength(1));
        await tester.binding.handlePopRoute();
        await tester.pump();
        if (late) await tester.pumpAndSettle();
        if (fail) {
          pending.completeError(const ExploreFailure('stale'));
        } else {
          pending.complete('2');
        }
        await tester.pumpAndSettle();
        expect(find.byType(KernelExplorer), findsOneWidget);
        expect(messages.single, contains(fail ? 'Giá trị đã thay đổi' : '· 2'));
        expect(tester.takeException(), isNull);
      });
    }
  }
  for (final viaStatic in [false, true]) {
    testWidgets('latest live choice wins via offline=$viaStatic', (
      tester,
    ) async {
      final c = await mount(tester, connected: true);
      final old = Completer<ScanResult>();
      c.results[Dataset.sys] = old.future;
      c.results[Dataset.sysctl] = Future.value(
        const ScanResult([EntryData('/proc/sys/new', 'new', '644')], false),
      );
      await tester.tap(find.byKey(const Key('tab-sys')));
      await tester.pump();
      if (viaStatic) {
        await tester.tap(find.byKey(const Key('tab-built')));
        await tester.pumpAndSettle();
      }
      await tester.tap(find.byKey(const Key('tab-sysctl')));
      await tester.pump();
      old.complete(
        const ScanResult([EntryData('/sys/stale', 'stale', '644')], false),
      );
      await tester.pumpAndSettle();
      expect(find.text('/proc/sys/new'), findsOneWidget);
      expect(find.text('/sys/stale'), findsNothing);
    });
  }
}
