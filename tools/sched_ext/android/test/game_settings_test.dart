// SPDX-License-Identifier: GPL-2.0-only
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:doracore_toolkit/dashboard.dart';
import 'package:doracore_toolkit/explorer.dart';
import 'package:doracore_toolkit/game_settings.dart';
import 'package:doracore_toolkit/kernel_index.dart';
import 'package:doracore_toolkit/main.dart';
import 'explorer_test.dart' show Demo, ChannelConsole;

const tables = {
  'DC_POLICY_1': '0 1 2 3:1200000 300000 600000 ',
  'DC_POLICY_2': '4 5 6:710000 1400000',
  'DC_POLICY_3': '7:800000 2000000 2900000',
};

void main() {
  test('CPU policies cover each slot once and reject foreign frequencies', () {
    final policies = BoostPolicy.decode(tables);
    expect(policies.first.frequencies, ['300000', '600000', '1200000']);
    final r = NodeReading('0 0 0 0 0 0 0 0', policies: policies);
    expect(r.supportsBoost(r.value), isTrue);
    expect(r.supportsBoost('0 300000 600000 0 1400000 0 0 2900000'), isTrue);
    expect(r.supportsBoost('0 0 0 0 0 0 0 300000'), isFalse);
    expect(r.supportsBoost('0 0'), isFalse);
    for (final third in [
      '',
      '6:800000',
      '8:800000',
      '7:0',
      '7:1 5000001',
      '7:not-a-rate',
    ]) {
      expect(
        () => BoostPolicy.decode({...tables, 'DC_POLICY_3': third}),
        throwsA(isA<ExploreFailure>()),
      );
    }
  });
  for (final vi in [true, false]) {
    testWidgets('dashboard opens gaming without connecting or writing vi=$vi', (
      tester,
    ) async {
      tester.view.devicePixelRatio = 1;
      tester.view.physicalSize = const Size(320, 690);
      addTearDown(tester.view.reset);
      final c = Demo()..vi = vi;
      addTearDown(c.dispose);
      await tester.pumpWidget(
        MaterialApp(
          theme: toolkitTheme(vi),
          home: Scaffold(
            body: SingleChildScrollView(
              child: Dashboard(c, (_) {
                fail('Unexpected navigation');
              }),
            ),
          ),
        ),
      );
      await tester.pumpAndSettle();
      final shortcut = find.byKey(const Key('game-shortcut'));
      await tester.ensureVisible(shortcut);
      await tester.pumpAndSettle();
      await tester.tap(shortcut);
      await tester.pumpAndSettle();
      expect(find.text('8.33 ms'), findsOneWidget);
      await tester.tap(find.byKey(const Key('budget-60')));
      await tester.pumpAndSettle();
      expect(find.text('16.67 ms'), findsOneWidget);
      final list = find.descendant(
        of: find.byType(ListView),
        matching: find.byType(Scrollable),
      );
      final last = find.text(vi ? 'Kết nối' : 'Connectivity');
      await tester.scrollUntilVisible(last, 320, scrollable: list);
      await tester.pumpAndSettle();
      final viewport = tester.getRect(list);
      expect(viewport.contains(tester.getCenter(last)), isTrue);
      expect(
        tester.state<ScrollableState>(list).position.pixels,
        greaterThan(500),
      );
      await tester.drag(list, const Offset(0, 2500));
      await tester.pumpAndSettle();
      expect(
        viewport.contains(tester.getCenter(find.text('16.67 ms'))),
        isTrue,
      );
      expect(c.root, isFalse);
      expect(c.changes, isEmpty);
      expect(tester.takeException(), isNull);
    });

    testWidgets('gaming shows denied root and allows retry vi=$vi', (
      tester,
    ) async {
      const channel = MethodChannel('dev.doracore.scx/control');
      final bridge =
          TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger;
      final c = ChannelConsole()
        ..vi = vi
        ..fixture = '644\t$selfAffinityPath';
      addTearDown(c.dispose);
      bool denied = true;
      bridge.setMockMethodCallHandler(channel, (call) async {
        if (call.method == 'read') return <String, String>{};
        expect(call.method, 'run');
        expect(call.arguments['args'].first, anyOf('dump', 'status'));
        return {
          'error': denied ? 'root' : '',
          'data': <String, String>{},
          'output': '',
        };
      });
      addTearDown(() => bridge.setMockMethodCallHandler(channel, null));
      await tester.pumpWidget(
        MaterialApp(
          theme: toolkitTheme(vi),
          home: KernelExplorer(c, group: 'game'),
        ),
      );
      await tester.pumpAndSettle();
      final connect = find.byKey(const Key('game-connect'));
      await tester.tap(connect);
      await tester.pumpAndSettle();
      final error = find.textContaining(
        vi ? 'Chưa được cấp root' : 'Root denied',
      );
      expect(error, findsOneWidget);
      expect(c.root, isFalse);
      denied = false;
      await tester.ensureVisible(connect);
      await tester.pumpAndSettle();
      await tester.tap(connect);
      await tester.pumpAndSettle();
      expect(c.root, isTrue);
      expect(error, findsNothing);
      expect(connect, findsNothing);
      expect(find.byKey(const Key('game-$selfAffinityPath')), findsOneWidget);
    });

    testWidgets(
      'select a single input boost policy and preserve other slots vi=$vi',
      (tester) async {
        tester.view.devicePixelRatio = 1;
        tester.view.physicalSize = const Size(320, 690);
        addTearDown(tester.view.reset);
        const channel = MethodChannel('dev.doracore.scx/control');
        final bridge =
            TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger;
        final calls = <List<String>>[];
        const old = '0 300000 600000 0 0 0 0 800000';
        const next = '0 300000 600000 0 1400000 1400000 1400000 800000';
        final c = ChannelConsole()
          ..vi = vi
          ..root = true
          ..fixture = '644\t$inputBoostPath';
        addTearDown(c.dispose);
        bridge.setMockMethodCallHandler(channel, (call) async {
          final args = List<String>.from(call.arguments['args'] as List);
          calls.add(args);
          return {
            'error': '',
            'data': {
              'DC_STATUS': 'ok',
              'DC_VALUE': args.first == 'read' ? old : next,
              ...tables,
            },
          };
        });
        addTearDown(() => bridge.setMockMethodCallHandler(channel, null));
        await tester.pumpWidget(
          MaterialApp(
            theme: toolkitTheme(vi),
            home: KernelExplorer(c, group: 'game'),
          ),
        );
        await tester.pumpAndSettle();
        final row = find.byKey(const ValueKey('game-$inputBoostPath'));
        await tester.ensureVisible(row);
        await tester.pumpAndSettle();
        await tester.tap(row);
        await tester.pumpAndSettle();
        expect(find.text(vi ? 'Nhiều mức' : 'Mixed levels'), findsOneWidget);
        final group = find.byKey(const Key('boost-4'));
        await tester.ensureVisible(group);
        await tester.pumpAndSettle();
        await tester.tap(group);
        await tester.pumpAndSettle();
        expect(find.text('300000 kHz'), findsNothing);
        await tester.tap(find.text('1400000 kHz'));
        await tester.pumpAndSettle();
        await tester.ensureVisible(find.text('apply'));
        await tester.pumpAndSettle();
        await tester.tap(find.text('apply'));
        await tester.pumpAndSettle();
        expect(calls, [
          ['read', inputBoostPath],
        ]);
        final submit = find.text('apply').last;
        await tester.ensureVisible(submit);
        await tester.pumpAndSettle();
        await tester.tap(submit);
        await tester.pumpAndSettle();
        expect(calls.last, ['write', inputBoostPath, next, old]);
        expect(tester.takeException(), isNull);
      },
    );
  }

  testWidgets(
    'frame tracking prompts and refreshes the dynamically created controls',
    (tester) async {
      const channel = MethodChannel('dev.doracore.scx/control');
      final bridge =
          TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger;
      final calls = <List<String>>[];
      final c = ChannelConsole()
        ..root = true
        ..fixture = '660\t$frameTrackingPath';
      addTearDown(c.dispose);
      bridge.setMockMethodCallHandler(channel, (call) async {
        final args = List<String>.from(call.arguments['args'] as List);
        calls.add(args);
        if (args.first == 'write') {
          c.fixture = '660\t$frameTrackingPath\n660\t$frameWindowPath';
        }
        return {
          'error': '',
          'data': {
            'DC_STATUS': 'ok',
            'DC_VALUE': args.first == 'read' ? '0' : '1',
          },
        };
      });
      addTearDown(() => bridge.setMockMethodCallHandler(channel, null));
      await tester.pumpWidget(
        MaterialApp(home: KernelExplorer(c, group: 'game')),
      );
      await tester.pumpAndSettle();
      final row = find.byKey(const Key('game-$frameTrackingPath'));
      await tester.ensureVisible(row);
      await tester.pumpAndSettle();
      await tester.tap(row);
      await tester.pumpAndSettle();
      await tester.tap(find.text('Bật'));
      await tester.pumpAndSettle();
      await tester.ensureVisible(find.text('apply'));
      await tester.pumpAndSettle();
      await tester.tap(find.text('apply'));
      await tester.pumpAndSettle();
      expect(calls, [
        ['read', frameTrackingPath],
      ]);
      expect(find.textContaining('đến khi khởi động lại'), findsWidgets);
      await tester.tap(find.text('apply').last);
      await tester.pumpAndSettle();
      expect(calls.last, ['write', frameTrackingPath, '1', '0']);
      expect(find.byKey(const Key('game-$frameWindowPath')), findsOneWidget);
    },
  );
  testWidgets('missing touch policy never falls back to free text', (
    tester,
  ) async {
    final c = Demo()..root = true;
    addTearDown(c.dispose);
    c.results[Dataset.controls] = Future.value(
      ScanResult(
        KernelIndex.parseLive((
          Dataset.controls,
          '644\t$inputBoostPath',
          await c.loadIndex().then((index) => index.rules),
        )),
        false,
      ),
    );
    c.readings[inputBoostPath] = '0 0 0 0 0 0 0 0';
    await tester.pumpWidget(
      MaterialApp(home: KernelExplorer(c, group: 'game')),
    );
    await tester.pumpAndSettle();
    final row = find.byKey(const Key('game-$inputBoostPath'));
    await tester.ensureVisible(row);
    await tester.pumpAndSettle();
    await tester.tap(row);
    await tester.pumpAndSettle();
    expect(find.text('apply'), findsNothing);
    expect(find.byType(TextFormField), findsNothing);
    expect(c.changes, isEmpty);
  });
}
