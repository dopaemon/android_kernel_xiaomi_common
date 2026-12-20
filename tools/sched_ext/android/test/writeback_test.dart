// SPDX-License-Identifier: GPL-2.0-only
import 'package:doracore_toolkit/console.dart';
import 'package:doracore_toolkit/kernel_index.dart';
import 'package:doracore_toolkit/main.dart';
import 'package:doracore_toolkit/writeback.dart';
import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';

class WritebackConsole extends Console {
  final writes = <List<String>>[];
  @override
  Future<void> send(List<String> args, {bool scheduler = false}) async {
    writes.add(args);
  }
}

void main() {
  test('writeback paths and exact bounds', () {
    for (final prefix in ['dirty_', 'dirty_background_']) {
      for (final suffix in ['ratio', 'bytes']) {
        expect(editorFor('/proc/sys/vm/$prefix$suffix'), 'system');
        expect(editorFor('/proc/sys/vm/$prefix${suffix}2'), isNull);
      }
    }
    for (final val in [
      '0',
      '-1',
      '+1',
      '1.0',
      '01048576',
      '1048575',
      '536870913',
      '1000000000',
      '1234567 ',
    ]) {
      expect(WritebackLimit.valid(val, true), isFalse, reason: val);
    }
    for (final val in ['1048576', '1048577', '536870912']) {
      expect(WritebackLimit.valid(val, true), isTrue);
    }
    for (final val in ['0', '-1', '01', '101', '5%', ' 5']) {
      expect(WritebackLimit.valid(val, false), isFalse);
    }
    expect(const WritebackLimit(false, '1', '0').supported, isTrue);
    expect(const WritebackLimit(false, '100', '0').supported, isTrue);
    expect(const WritebackLimit(false, '0', '0').supported, isTrue);
    expect(const WritebackLimit(false, '0', '1048577').display, '1048577 B');
    expect(const WritebackLimit(false, '0', '67108864').display, '64 MiB');
    for (final pair in [
      ('1', '1048576'),
      ('0', ''),
      ('', '0'),
      ('0', '999'),
      ('101', '0'),
    ]) {
      expect(WritebackLimit(false, pair.$1, pair.$2).supported, isFalse);
    }
  });
  testWidgets(
    'legacy companion warns and offers verified save without a sysctl change',
    (tester) async {
      final c = WritebackConsole()
        ..root = true
        ..vi = false;
      c.data.addAll({'meta.module': '1', 'meta.bytes_boot': '0'});
      addTearDown(c.dispose);
      const limit = WritebackLimit(false, '0', '67108864');
      await tester.pumpWidget(
        MaterialApp(home: Scaffold(body: WritebackEntry(c, limit))),
      );
      await tester.tap(find.text(limit.title(false)));
      await tester.pumpAndSettle();
      expect(find.textContaining('Boot 2.3'), findsOneWidget);
      await tester.ensureVisible(find.text('Save current value'));
      await tester.tap(find.text('Save current value'));
      await tester.pumpAndSettle();
      expect(find.textContaining('Verify and save'), findsOneWidget);
      expect(c.writes, isEmpty);
      await tester.tap(find.text('apply'));
      await tester.pumpAndSettle();
      expect(c.writes, [
        ['writeback', limit.path(true), '67108864', '0', '67108864'],
      ]);
    },
  );
  for (final vi in [true, false]) {
    testWidgets('review writeback switch and keep expected pair vi=$vi', (
      tester,
    ) async {
      tester.view.devicePixelRatio = 1;
      tester.view.physicalSize = const Size(320, 650);
      tester.platformDispatcher.textScaleFactorTestValue = 1.35;
      addTearDown(tester.view.reset);
      addTearDown(tester.platformDispatcher.clearTextScaleFactorTestValue);
      final c = WritebackConsole()
        ..root = true
        ..vi = vi;
      addTearDown(c.dispose);
      final limit = vi
          ? const WritebackLimit(false, '20', '0')
          : const WritebackLimit(true, '0', '67108864');
      await tester.pumpWidget(
        MaterialApp(
          theme: toolkitTheme(vi),
          home: Scaffold(body: WritebackEntry(c, limit)),
        ),
      );
      await tester.tap(find.text(limit.title(vi)));
      await tester.pumpAndSettle();
      final review = find.byKey(const Key('writeback-review'));
      final input = find.byKey(const Key('writeback-value'));
      expect(tester.widget<FilledButton>(review).onPressed, isNotNull);
      await tester.tap(find.text(vi ? 'Số byte' : 'Ratio %'));
      await tester.pumpAndSettle();
      expect(tester.widget<TextField>(input).controller!.text, isEmpty);
      await tester.enterText(input, vi ? '1048575' : '101');
      await tester.pumpAndSettle();
      expect(tester.widget<FilledButton>(review).onPressed, isNull);
      if (vi) {
        await tester.ensureVisible(find.text('64 MiB'));
        await tester.tap(find.text('64 MiB'));
      } else {
        await tester.enterText(input, '10');
      }
      await tester.pumpAndSettle();
      await tester.ensureVisible(review);
      await tester.tap(review);
      await tester.pumpAndSettle();
      expect(c.writes, isEmpty);
      expect(find.textContaining('${limit.path(!vi)} → 0'), findsOneWidget);
      await tester.tap(find.text('apply'));
      await tester.pumpAndSettle();
      expect(c.writes, [
        [
          'writeback',
          limit.path(vi),
          vi ? '67108864' : '10',
          limit.ratio,
          limit.bytes,
        ],
      ]);
      expect(tester.takeException(), isNull);
    });
  }
}
