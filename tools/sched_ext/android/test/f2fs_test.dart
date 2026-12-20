// SPDX-License-Identifier: GPL-2.0-only
import 'package:doracore_toolkit/explorer.dart';
import 'package:doracore_toolkit/f2fs_settings.dart';
import 'package:doracore_toolkit/kernel_index.dart';
import 'package:doracore_toolkit/main.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'explorer_test.dart' show ChannelConsole;

const pin =
    'f2fs=254:0:12:22:843:25:rw,discard,block,compress,age,logs6,atgc,gc';

void main() {
  test('F2FS requires a complete volume identity and known mount state', () {
    for (final data in [
      {'DC_PIN': pin},
      {'DC_F2FS': 'ready'},
      {'DC_PIN': pin, 'DC_F2FS': 'other'},
      {'DC_PIN': 'f2fs=254:0:12:22:843:25:ro', 'DC_F2FS': 'ready'},
      {'DC_PIN': '$pin,unexpected', 'DC_F2FS': 'ready'},
      {'DC_PIN': 'f2fs=254:0:12:22:843:rw', 'DC_F2FS': 'ready'},
    ]) {
      expect(() => decodeF2fs('1', data), throwsA(isA<ExploreFailure>()));
    }
    expect(decodeF2fs('1', const {'DC_PIN': pin, 'DC_F2FS': 'ready'}).pin, pin);
  });
  for (final (mode, current) in [('444', '20'), ('644', '0')]) {
    testWidgets(
      'Mount permits writes but row is read-only at $mode / $current',
      (tester) async {
        const path = '/sys/fs/f2fs/dm-0/compress_percent';
        final c = ChannelConsole()
          ..root = true
          ..vi = false
          ..fixture = '$mode\t$path';
        addTearDown(c.dispose);
        const channel = MethodChannel('dev.doracore.scx/control');
        final bridge =
            TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger;
        bridge.setMockMethodCallHandler(channel, (call) async {
          expect(call.arguments['args'], ['read', path]);
          return {
            'error': '',
            'data': {
              'DC_STATUS': 'ok',
              'DC_VALUE': current,
              'DC_PIN': pin.replaceFirst(',gc', ',merge'),
              'DC_F2FS': 'ready',
            },
          };
        });
        addTearDown(() => bridge.setMockMethodCallHandler(channel, null));
        await tester.pumpWidget(MaterialApp(home: KernelExplorer(c)));
        await tester.pumpAndSettle();
        await tester.tap(find.textContaining(path));
        await tester.pumpAndSettle();
        expect(find.text('dm-0 · View only'), findsOneWidget);
        expect(find.textContaining('Read/write'), findsNothing);
        expect(find.text('apply'), findsNothing);
      },
    );
  }
  for (final locked in [true, false]) {
    testWidgets('F2FS volume details and confirmed target, locked=$locked', (
      tester,
    ) async {
      tester.view.devicePixelRatio = 1;
      tester.view.physicalSize = const Size(320, 690);
      addTearDown(tester.view.reset);
      const channel = MethodChannel('dev.doracore.scx/control');
      final path =
          '${f2fsRoot}dm-0/${locked ? 'compress_percent' : 'iostat_enable'}';
      final c = ChannelConsole()
        ..root = true
        ..vi = !locked
        ..fixture = '644\t$path\n644\t/proc/sys/kernel/sched_burst_smoothness';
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
            'DC_VALUE': locked || args.first == 'write' ? '0' : '1',
            'DC_STATUS': 'ok',
            'DC_F2FS': locked ? 'compress' : 'ready',
            'DC_PIN': locked ? pin.replaceFirst(',compress', '') : pin,
          },
        };
      });
      addTearDown(() => bridge.setMockMethodCallHandler(channel, null));
      await tester.pumpWidget(
        MaterialApp(
          theme: toolkitTheme(!locked),
          home: KernelExplorer(c, query: f2fsRoot),
        ),
      );
      await tester.pumpAndSettle();
      expect(find.textContaining('sched_burst_smoothness'), findsNothing);
      await tester.tap(find.textContaining(path));
      await tester.pumpAndSettle();
      expect(find.byType(F2fsCard), findsOneWidget);
      expect(tester.takeException(), isNull);
      if (locked) {
        expect(find.text('Compressed cache is disabled.'), findsOneWidget);
        expect(find.text('apply'), findsNothing);
        expect(calls.length, 1);
        return;
      }
      expect(find.textContaining('xóa bộ đếm'), findsOneWidget);
      await tester.ensureVisible(find.text('0'));
      await tester.tap(find.text('0'));
      await tester.pumpAndSettle();
      await tester.ensureVisible(find.text('apply'));
      await tester.tap(find.text('apply'));
      await tester.pumpAndSettle();
      expect(calls.length, 1);
      expect(find.textContaining('xóa bộ đếm'), findsWidgets);
      await tester.ensureVisible(find.text('apply').last);
      await tester.tap(find.text('apply').last);
      await tester.pumpAndSettle();
      expect(calls.last, ['write', path, '0', '1', pin]);
      expect(tester.takeException(), isNull);
    });
  }
}
