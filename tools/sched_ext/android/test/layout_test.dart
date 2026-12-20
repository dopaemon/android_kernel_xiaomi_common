// SPDX-License-Identifier: GPL-2.0-only
import 'dart:io';
import 'package:doracore_toolkit/console.dart';
import 'package:doracore_toolkit/main.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';

void main() {
  final binding = TestWidgetsFlutterBinding.ensureInitialized();
  const channel = MethodChannel('dev.doracore.scx/control');
  final dictionary = File(
    'android/app/src/main/assets/toolkit.json',
  ).readAsStringSync();
  final commands = <String>[];
  var mode = 'off';
  var gpuModel = 'Adreno 730';
  setUp(() {
    commands.clear();
    gpuModel = 'Adreno 730';
    mode = 'off';
    binding.defaultBinaryMessenger.setMockMethodCallHandler(channel, (
      call,
    ) async {
      switch (call.method) {
        case 'dictionary':
          return dictionary;
        case 'prefs':
          return {'dark': true, 'vi': true};
        case 'read':
          return {
            'info.model': 'Xiaomi 12S Pro',
            'info.android': '16',
            'info.mem': '8064 4926',
            'bat.cap': '100',
            'bat.temp': '305',
            'irq.ncpu': '8',
            'display.rates': '60 90 120 144',
            'display.current': '120',
          };
        case 'run':
          final args = call.arguments['args'] as List;
          commands.add(args.join(' '));
          if (args.first == 'start') mode = args.last;
          if (args.first == 'stop') mode = 'off';
          return {
            'error': '',
            'output': '',
            'data': {
              'meta.identity': 'node',
              'meta.boot': '1',
              'DC_STATE': mode,
              'DC_BORE': '1',
              'cpu.0.path': '/sys/devices/system/cpu/cpufreq/policy0',
              'cpu.0.cpus': '0 1 2 3',
              'cpu.0.gov': 'schedutil',
              'cpu.0.govs': 'schedutil performance',
              'gpu.model': gpuModel,
              'gpu.gov': 'msm-adreno-tz',
              'gpu.govs': 'msm-adreno-tz',
              'gpu.max': '800',
              'gpu.throttle': '1',
              'display.force': '0',
              'display.mode': 'auto',
              'bat.night': '1',
              'vm.dirty': '20',
              'oom.apps': 'com.android.phone',
              'bore': '1',
            },
          };
        default:
          return null;
      }
    });
  });
  tearDown(
    () =>
        binding.defaultBinaryMessenger.setMockMethodCallHandler(channel, null),
  );
  for (final (size, scale) in [
    (const Size(320, 650), 1.4),
    (const Size(360, 800), 1.0),
    (const Size(412, 915), 1.0),
    (const Size(915, 412), 1.15),
    (const Size(800, 1150), 1.0),
  ]) {
    testWidgets(
      'balanced margins, navigation and readable panels at $size x $scale',
      (tester) async {
        tester.view.devicePixelRatio = 1;
        tester.view.physicalSize = size;
        tester.platformDispatcher.textScaleFactorTestValue = scale;
        addTearDown(tester.view.reset);
        addTearDown(tester.platformDispatcher.clearTextScaleFactorTestValue);
        final c = Console();
        await tester.pumpWidget(Toolkit(console: c));
        await tester.pumpAndSettle();
        for (final id in ['hero', 'gauges', 'scheduler-tile', 'nav-display']) {
          final rect = tester.getRect(find.byKey(Key(id)));
          expect(rect.center.dx, closeTo(size.width / 2, .1), reason: id);
        }
        expect(commands, isEmpty);
        await c.refresh(connect: true);
        await tester.pumpAndSettle();
        for (final id in [
          'cpu',
          'scx',
          'gpu',
          'display',
          'battery',
          'system',
          'info',
          'home',
        ]) {
          await c.go(id);
          await tester.pumpAndSettle();
          if (id == 'gpu') {
            expect(find.text('Driver cố định'), findsOneWidget);
            expect(find.text(c.t('throttle')), findsNothing);
          }
          if (id != 'home') {
            expect(
              tester.getCenter(find.byKey(const Key('page-title'))).dx,
              closeTo(size.width / 2, .1),
              reason: id,
            );
          }
          expect(tester.takeException(), isNull, reason: id);
        }
        expect(
          commands.every(
            (cmd) => cmd.startsWith('dump ') || cmd.startsWith('status '),
          ),
          isTrue,
        );
        await tester.pumpWidget(const SizedBox());
      },
    );
  }
  testWidgets('the Adreno540v2 fallback retains the A540-only toggle', (
    tester,
  ) async {
    gpuModel = 'Adreno540v2';
    final c = Console();
    await tester.pumpWidget(Toolkit(console: c));
    await tester.pumpAndSettle();
    await c.refresh(connect: true);
    await c.go('gpu');
    await tester.pumpAndSettle();
    expect(find.text(c.t('throttle')), findsOneWidget);
    await tester.pumpWidget(const SizedBox());
  });
  testWidgets('selecting a scheduler does not apply it until requested', (
    tester,
  ) async {
    final c = Console();
    await tester.pumpWidget(Toolkit(console: c));
    await tester.pumpAndSettle();
    await c.go('scx');
    await c.refresh(connect: true);
    await tester.pumpAndSettle();
    await tester.tap(find.byKey(const Key('mode-vtime')));
    await tester.pumpAndSettle();
    expect(mode, 'off');
    final apply = find.text('Áp dụng · SCX · Vtime');
    await tester.ensureVisible(apply);
    await tester.tap(apply);
    await tester.pumpAndSettle();
    expect(mode, 'vtime');
    await tester.pumpWidget(const SizedBox());
  });
}
