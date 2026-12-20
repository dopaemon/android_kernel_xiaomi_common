// SPDX-License-Identifier: GPL-2.0-only
import 'dart:async';
import 'dart:io';

import 'package:doracore_toolkit/console.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';

const _channel = MethodChannel('dev.doracore.scx/control');
const _tick = Duration(milliseconds: 2500);

class _Android {
  final commands = <String>[];
  final dictionary = File(
    'android/app/src/main/assets/toolkit.json',
  ).readAsStringSync();
  int reads = 0;
  bool denied = false;
  String speed = '1000000';
  Completer<void>? hold;
  Object? saved;

  Future<Object?> handle(MethodCall call) async {
    switch (call.method) {
      case 'prefs':
        return {'vi': true, 'dark': false};
      case 'dictionary':
        return dictionary;
      case 'save':
        saved = call.arguments;
        return null;
      case 'exportBoot':
        return true;
      case 'read':
        reads++;
        return {
          'info.mem': '4096 1000',
          'bat.cap': '88',
          'display.current': '60',
        };
      case 'run':
        final args = (call.arguments['args'] as List).join(' ');
        final scheduler = call.arguments['scx'] as bool;
        commands.add(scheduler ? 'scx $args' : args);
        final wait = hold;
        hold = null;
        if (wait != null) await wait.future;
        return {
          'output': denied ? 'Permission denied' : 'ok',
          'error': denied ? 'root' : '',
          'data': {
            if (scheduler) ...{
              'DC_STATE': 'off',
              'DC_BORE': '1',
            } else ...{
              'meta.identity': 'node',
              if (args == 'dump cpu') 'cpu.0.cur': speed,
              if (args == 'dump gpu') 'gpu.clk': '500000000',
              if (args == 'dump info') 'info.kernel': '6.6-DoraCore',
            },
          },
        };
      default:
        throw UnsupportedError(call.method);
    }
  }
}

void main() {
  final binding = TestWidgetsFlutterBinding.ensureInitialized();
  late Console console;
  late _Android android;

  // Initialize the queue and timer in the widget test's fake clock.
  Future<void> run(WidgetTester tester, Future<void> Function() body) async {
    android = _Android();
    console = Console();
    binding.defaultBinaryMessenger.setMockMethodCallHandler(
      _channel,
      android.handle,
    );
    try {
      await tester.pumpWidget(
        MaterialApp(
          navigatorKey: console.navigatorKey,
          home: const Scaffold(body: Text('Home')),
        ),
      );
      await console.init();
      await body();
    } finally {
      console.dispose();
      binding.defaultBinaryMessenger.setMockMethodCallHandler(_channel, null);
      binding.handleAppLifecycleStateChanged(AppLifecycleState.resumed);
    }
  }

  testWidgets('local metrics, preferences, help and ZIP export need no root', (
    tester,
  ) async {
    await run(tester, () async {
      expect(console.ready, isTrue);
      expect(console.dark, isFalse);
      expect(console.t('display'), 'Màn hình');
      expect(console.help('gov').$2, isNot(contains('<b>')));
      expect(console.help('gov').$2, contains('walt'));
      await console.toggleLanguage();
      await console.toggleTheme();
      expect(console.t('display'), 'Display');
      expect(android.saved, {'vi': false, 'dark': true});
      final notices = <String>[];
      console.feedback = (title, message) => notices.add('$title $message');
      await console.exportBoot();
      expect(notices.single, contains('DoraCore-Toolkit-Boot.zip'));
      await console.go('battery');
      await console.refresh();
      await tester.pump(_tick);
      await console.send(['reset']);
      expect(console.value('bat.cap', '%'), '88%');
      expect(console.root, isFalse);
      expect(android.commands, isEmpty);
    });
  });

  testWidgets(
    'only explicit connect enters root and denial clears privileged state',
    (tester) async {
      await run(tester, () async {
        await console.refresh(connect: true);
        expect(console.root, isTrue);
        expect(console.scxName, 'BORE');
        expect(console.show('cpu.0.cur', 1000, 0, ' MHz'), '1000 MHz');
        expect(console.show('gpu.clk', 1e6, 0, ' MHz'), '500 MHz');
        expect(console.d('info.mem'), '4096 1000');
        expect(console.d('info.kernel'), '6.6-DoraCore');
        await tester.pump(_tick);
        expect(android.commands, [
          'dump info',
          'dump cpu',
          'dump gpu',
          'scx status vtime',
        ]);
        android.denied = true;
        await console.refresh();
        expect(console.root, isFalse);
        expect(console.scx, isEmpty);
        expect(console.has('gpu.clk'), isFalse);
        expect(console.n('bat.cap'), 88);
        expect(console.details, 'Permission denied');
        expect(console.error, contains('Magisk'));
        android.commands.clear();
        await console.go('scx');
        await console.send(['start', 'vtime'], scheduler: true);
        await tester.pump(_tick);
        expect(android.commands, isEmpty);
      });
    },
  );

  testWidgets('polls pause during dialogs and background lifecycle states', (
    tester,
  ) async {
    await run(tester, () async {
      await console.go('cpu');
      await console.refresh(connect: true);
      android.commands.clear();
      final before = android.reads;
      final dialog = showDialog<void>(
        context: tester.element(find.text('Home')),
        builder: (_) => const AlertDialog(title: Text('Confirm')),
      );
      await tester.pumpAndSettle();
      await tester.pump(_tick);
      expect(android.reads, before);
      console.navigatorKey.currentState!.pop();
      await tester.pumpAndSettle();
      await dialog;
      await tester.pump(_tick);
      expect(android.commands, ['dump cpu']);

      android.commands.clear();
      binding.handleAppLifecycleStateChanged(AppLifecycleState.paused);
      await tester.pump(_tick * 2);
      expect(android.commands, isEmpty);
      binding.handleAppLifecycleStateChanged(AppLifecycleState.resumed);
      await tester.pump();
      expect(android.commands, ['dump cpu', 'scx status vtime']);
      android.commands.clear();
      await tester.pump(_tick - const Duration(milliseconds: 1));
      expect(android.commands, isEmpty);
      await tester.pump(const Duration(milliseconds: 1));
      expect(android.commands, ['dump cpu']);
    });
  });

  testWidgets('late CPU poll cannot update a new page or read a skipped page', (
    tester,
  ) async {
    await run(tester, () async {
      await console.go('cpu');
      await console.refresh(connect: true);
      android.commands.clear();
      final previous = console.d('cpu.0.cur');
      android.speed = '2200000';
      final pending = android.hold = Completer<void>();
      await tester.pump(_tick);
      expect(android.commands, ['dump cpu']);
      final frames = <String>[];
      console.addListener(() => frames.add(console.d('cpu.0.cur')));
      final skipped = console.go('battery');
      final next = console.go('gpu');
      expect(console.page, 'gpu');
      expect(console.d('cpu.0.cur'), previous);
      pending.complete();
      await Future.wait([skipped, next]);
      expect(frames, isNot(contains(android.speed)));
      expect(android.commands, ['dump cpu', 'dump gpu']);
      expect(console.has('cpu.0.cur'), isFalse);
      expect(console.n('gpu.clk'), 500000000);
    });
  });

  testWidgets('input suspension waits for active poll and remains temporary', (
    tester,
  ) async {
    await run(tester, () async {
      await console.go('battery');
      await console.refresh(connect: true);
      android.commands.clear();
      final pending = android.hold = Completer<void>();
      await tester.pump(_tick);
      expect(console.busy, isFalse);
      final send = console.send([
        'set',
        '/sys/class/qcom-battery/input_suspend',
        '1',
      ]);
      expect(console.busy, isTrue);
      await console.send(['reset']);
      await tester.pump(_tick * 2);
      expect(android.commands, ['dump battery']);
      pending.complete();
      await send;
      expect(console.busy, isFalse);
      expect(android.commands, [
        'dump battery',
        'set /sys/class/qcom-battery/input_suspend 1 nopersist',
        'dump battery',
      ]);
    });
  });
}
