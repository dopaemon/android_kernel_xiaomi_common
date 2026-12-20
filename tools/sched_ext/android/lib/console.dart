// SPDX-License-Identifier: GPL-2.0-only
import 'dart:async';
import 'dart:convert';

import 'package:flutter/services.dart';
import 'package:flutter/widgets.dart';
import 'kernel_index.dart';
import 'f2fs_settings.dart';
import 'package:flutter/foundation.dart';

typedef _Result = ({Map<String, String> data, String error, String output});

/// The Android side owns the shell and the assets. Only a user-initiated
/// connection can start a root session, which ends when access fails.
class Console extends ChangeNotifier with WidgetsBindingObserver {
  static const _channel = MethodChannel('dev.doracore.scx/control');
  static const _live = {'cpu', 'gpu', 'battery', 'scx'};
  static const _bootFile = 'DoraCore-Toolkit-Boot.zip';

  final navigatorKey = GlobalKey<NavigatorState>();
  void Function(String title, String message)? feedback;

  bool vi = true, dark = true, root = false, busy = false, ready = false;
  String page = 'home', details = '', _error = '';
  final Map<String, String> data = {}, scx = {}, _local = {};
  Map<String, dynamic> _dictionary = {};
  Future<void> _queue = Future.value();
  Timer? _timer;
  bool _disposed = false, _visible = true, _started = false;
  int _pending = 0, _navigation = 0;

  String l(String vi, String en) => this.vi ? vi : en;
  String t(String key) => _dictionary['T']?[l('vi', 'en')]?[key] ?? key;
  (String, String) help(String key) {
    final entry = _dictionary['HELP']?[l('vi', 'en')]?[key];
    if (entry case [String title, List lines]) {
      return (t(title), lines.join('\n\n').replaceAll(RegExp(r'</?b>'), ''));
    }
    return (t(key), t('none'));
  }

  String d(String key) => data[key] ?? '';
  bool has(String key) => d(key).isNotEmpty && d(key) != 'null';
  int n(String key) => int.tryParse(d(key)) ?? 0;
  String value(String key, [String unit = '']) =>
      has(key) ? d(key) + unit : '—';
  String show(String key, num scale, int precision, String unit) {
    final raw = num.tryParse(d(key));
    if (raw == null || !raw.isFinite || scale == 0) return '—';
    return (raw / scale).toStringAsFixed(precision) + unit;
  }

  List<String> words(String raw) =>
      raw.trim().isEmpty ? [] : raw.trim().split(RegExp(r'\s+'));

  String get scxName {
    if (!root) return l('Chưa kết nối', 'Not connected');
    return switch (scx['DC_STATE']) {
      'off' => scx['DC_BORE'] == '1' ? 'BORE' : l('Mặc định', 'Default'),
      'foreign' => 'SCX · ${scx['DC_OPS'] ?? '—'}',
      'vtime' => 'SCX · Vtime',
      'partial' => 'SCX · ${l("Từng tác vụ", "Partial")}',
      'fifo' => 'SCX · FIFO',
      _ => t('none'),
    };
  }

  String get error => _message(_error);
  String _message(String code) => switch (code) {
    '' => '',
    'kernel' || 'NOT_DORACORE' => l(
      'Cần kernel DoraCore tương thích.',
      'A compatible DoraCore kernel is required.',
    ),
    'btf' => l('Không đọc được BTF của kernel.', 'Kernel BTF is unavailable.'),
    'foreign' => l(
      'SCX đang được ứng dụng khác quản lý.',
      'Another app manages SCX.',
    ),
    'busy' => l('Đang xử lý. Hãy thử lại.', 'Busy. Try again.'),
    'timeout' => l(
      'Hết thời gian chờ. Hãy làm mới.',
      'Timed out. Refresh to check.',
    ),
    'root' => l(
      'Chưa được cấp root. Kiểm tra Magisk hoặc KernelSU.',
      'Root denied. Check Magisk or KernelSU.',
    ),
    'attach' ||
    'binary' => l('Không nạp được scx_simple.', 'Could not load scx_simple.'),
    'dirty_unsaved' => l(
      'Ngưỡng đang có hiệu lực nhưng chưa lưu được. Mở lại và chọn Lưu giá trị hiện tại.',
      'The limit is active but was not saved. Reopen it and choose Save current value.',
    ),
    'dirty_stale' => l(
      'Ngưỡng ghi đã đổi. Kiểm tra lại trước khi áp dụng.',
      'The writeback limit changed. Check the new values before applying.',
    ),
    'dirty_invalid' => l(
      'Cần kiểm tra lại ngưỡng theo byte và phần trăm.',
      'Check the byte and percentage limits.',
    ),
    'dirty_verify' => l(
      'Đã gửi thay đổi nhưng chưa xác nhận được cả hai ngưỡng.',
      'Change sent. The two limits could not be verified.',
    ),
    'storage' => l(
      'Không thể lưu cấu hình.',
      'Unable to save the configuration.',
    ),
    _ => l('Không thể thực hiện yêu cầu.', 'Request failed.'),
  };

  void _notify() {
    if (!_disposed) notifyListeners();
  }

  void _report(String title, String message) {
    if (!_disposed) feedback?.call(title, message);
  }

  // Commands and reads share a queue. Background polls never disable controls
  // and are dropped if a newer request arrives while the channel is busy.
  Future<void> _enqueue(
    Future<void> Function() work, {
    bool exclusive = false,
  }) {
    if (_disposed) return Future.value();
    _pending++;
    if (exclusive) busy = true;
    final next = _queue.then((_) async {
      try {
        if (!_disposed) await work();
      } on Exception catch (e) {
        _error = 'command';
        details = e.toString();
        if (exclusive) _report(error, details);
      } finally {
        _pending--;
        if (exclusive) busy = false;
        _notify();
      }
    });
    _queue = next;
    if (exclusive) _notify();
    return next;
  }

  Future<void> init() {
    if (_started || _disposed) return _queue;
    _started = true;
    final binding = WidgetsBinding.instance;
    binding.addObserver(this);
    _visible =
        binding.lifecycleState == null ||
        binding.lifecycleState == AppLifecycleState.resumed;
    return _enqueue(() async {
      try {
        final prefs = await _channel.invokeMapMethod<String, bool>('prefs');
        vi = prefs?['vi'] ?? vi;
        dark = prefs?['dark'] ?? dark;
        final json = await _channel.invokeMethod<String>('dictionary');
        if (json != null) {
          _dictionary = jsonDecode(json) as Map<String, dynamic>;
        }
      } finally {
        ready = true;
        _startTimer();
        await _readLocal();
      }
    });
  }

  bool get _canPoll =>
      !_disposed &&
      _visible &&
      ready &&
      !busy &&
      !(navigatorKey.currentState?.canPop() ?? false);

  void _startTimer() {
    if (_disposed || !_visible || !ready) return;
    _timer?.cancel();
    _timer = Timer.periodic(const Duration(milliseconds: 2500), (_) {
      if (!_canPoll || _pending != 0) return;
      unawaited(_refresh(poll: true));
    });
  }

  @override
  void didChangeAppLifecycleState(AppLifecycleState state) {
    final resumed = state == AppLifecycleState.resumed;
    if (_disposed || resumed == _visible) return;
    _visible = resumed;
    _timer?.cancel();
    if (!_visible || !ready) return;
    _startTimer();
    if (_canPoll && _pending == 0) unawaited(refresh());
  }

  @override
  void dispose() {
    _disposed = true;
    _timer?.cancel();
    if (_started) WidgetsBinding.instance.removeObserver(this);
    feedback = null;
    super.dispose();
  }

  Future<void> _readLocal() async {
    if (_disposed) return;
    final readings = await _channel.invokeMapMethod<String, String>('read');
    if (_disposed || readings == null) return;
    _local
      ..clear()
      ..addAll(readings);
    if (!root) data.clear();
    for (final entry in readings.entries) {
      final key = entry.key;
      if (!has(key) ||
          key == 'info.mem' ||
          key == 'info.uptime' ||
          key == 'display.current' ||
          (page != 'battery' && key.startsWith('bat.'))) {
        data[key] = entry.value;
      }
    }
  }

  Future<_Result> _run(List<String> args, {bool scheduler = false}) async {
    final result = await _channel.invokeMapMethod<String, dynamic>('run', {
      'scx': scheduler,
      'args': args,
    });
    return (
      data: Map<String, String>.from(result?['data'] ?? const {}),
      error: result?['error'] as String? ?? 'command',
      output: result?['output'] as String? ?? '',
    );
  }

  void _disconnect(_Result result) {
    root = false;
    _error = result.error;
    details = result.output;
    scx.clear();
    data
      ..clear()
      ..addAll(_local);
  }

  Future<void> go(String target) {
    if (_disposed || page == target) return Future.value();
    page = target;
    _navigation++;
    _notify();
    return refresh();
  }

  Future<void> refresh({bool connect = false}) {
    if (connect && busy) return _queue;
    return _refresh(connect: connect);
  }

  Future<void> _refresh({bool connect = false, bool poll = false}) {
    final navigation = _navigation;
    return _enqueue(() async {
      if (!connect && navigation != _navigation) return;
      if (poll && !_canPoll) return;
      await _readLocal();
      if (_disposed || (!root && !connect)) return;
      if (!connect && navigation != _navigation) return;
      if (poll && (!_canPoll || !_live.contains(page))) return;
      await _readRoot(poll: poll);
    }, exclusive: connect);
  }

  Future<void> _readRoot({bool poll = false}) async {
    final current = page;
    final navigation = _navigation;
    final sections = switch (current) {
      'home' => ['info', 'cpu', 'gpu'],
      'scx' => ['meta'],
      _ => [current],
    };
    final snapshot = <String, String>{..._local};
    for (final section in sections) {
      if (_disposed || (poll && !_canPoll)) return;
      final result = await _run(['dump', section]);
      if (_disposed) return;
      if (result.error.isNotEmpty) {
        _disconnect(result);
        return;
      }
      root = true;
      _error = details = '';
      if (navigation != _navigation || (poll && !_canPoll)) return;
      for (final entry in result.data.entries) {
        if (entry.value.isNotEmpty || entry.key.startsWith('oom.')) {
          snapshot[entry.key] = entry.value;
        }
      }
    }
    if (current == 'scx' ||
        (!poll && (current == 'home' || current == 'cpu'))) {
      final status = await _run(['status', 'vtime'], scheduler: true);
      if (_disposed || navigation != _navigation || (poll && !_canPoll)) return;
      if (status.error == 'root') {
        _disconnect(status);
        return;
      }
      scx
        ..clear()
        ..addAll(status.data);
      if (status.error.isNotEmpty) scx['failure'] = status.error;
    }
    data
      ..clear()
      ..addAll(snapshot);
  }

  Future<void> send(List<String> args, {bool scheduler = false}) {
    if (_disposed || busy || args.isEmpty) return Future.value();
    if (!root) {
      _report('', l('Hãy kết nối root trước.', 'Connect root first.'));
      return Future.value();
    }
    final command = List<String>.of(args);
    if (!scheduler &&
        command.length == 3 &&
        command[0] == 'set' &&
        command[1].endsWith('/input_suspend')) {
      command.add('nopersist');
    }
    return _enqueue(() async {
      if (!root) return;
      final result = await _run(command, scheduler: scheduler);
      if (_disposed) return;
      if (result.error.isNotEmpty) {
        if (result.error == 'root' ||
            (!scheduler && result.error == 'kernel')) {
          _disconnect(result);
        }
        if (command.first == 'writeback' && root) {
          _report(_message(result.error), '');
          if (!_disposed) await _readRoot();
        } else {
          _report(_message(result.error), result.output);
        }
        return;
      }
      if (scheduler) {
        scx
          ..clear()
          ..addAll(result.data);
      }
      if (command.first == 'check') {
        _report(l('Kết quả kiểm tra', 'Check results'), result.output);
        return;
      }
      if (command.first == 'reset') {
        data
          ..clear()
          ..addAll(_local);
      }
      _report(
        '',
        t({'force', 'reset'}.contains(command.first) ? 'reboot' : 'applied'),
      );
      await _readLocal();
      if (!_disposed) await _readRoot();
    }, exclusive: true);
  }

  Future<void> whenIdle() async {
    while (!_disposed && busy) {
      await _queue;
    }
  }

  Future<KernelIndex>? _index;

  Future<KernelIndex> loadIndex() => _index ??= _loadIndex();
  Future<KernelIndex> _loadIndex() async {
    try {
      final registry = await _channel.invokeMethod<String>('registry');
      if (registry == null) throw const ExploreFailure('registry');
      return await KernelIndex.load(registry);
    } catch (_) {
      _index = null;
      rethrow;
    }
  }

  Future<_Result> _explore(List<String> args) async {
    if (!root || _disposed) throw const ExploreFailure('root');
    if (busy) throw const ExploreFailure('busy');
    _Result? result;
    await _enqueue(() async {
      if (!root) return;
      final reply = await _channel.invokeMapMethod<String, dynamic>('explore', {
        'args': args,
      });
      final raw = reply?['data'] as Map?;
      final r = (
        data: Map<String, String>.from(raw ?? const {}),
        output: reply?['output'] as String? ?? '',
        error: reply?['error'] as String? ?? 'incomplete',
      );
      result = r;
      if (['root', 'kernel', 'NOT_DORACORE'].contains(r.error)) _disconnect(r);
    }, exclusive: true);
    final r = result;
    if (r == null || _disposed) throw const ExploreFailure('incomplete');
    if (r.error.isNotEmpty) throw ExploreFailure(r.error);
    return r;
  }

  Future<ScanResult> scan(Dataset source) async {
    if (!source.live) throw ArgumentError.value(source);
    final index = await loadIndex();
    final r = await _explore(['scan', source.name]);
    final status = r.data['DC_STATUS'];
    if (status != 'ok' && status != 'truncated') {
      throw const ExploreFailure('incomplete');
    }
    final rows = await compute(KernelIndex.parseLive, (
      source,
      r.output,
      index.rules,
    ));
    return ScanResult(rows, status == 'truncated');
  }

  Future<DelayScan> checkAutosuspend() async {
    final r = await _explore(['scan', 'autosuspend']);
    final status = r.data['DC_STATUS'];
    if (status != 'ok' && status != 'truncated') {
      throw const ExploreFailure('incomplete');
    }
    return DelayScan.parse(r.output, status == 'truncated');
  }

  Future<void> slabAction(String path, {required bool execute}) async {
    if (SlabAction.forPath(path) == null) throw const ExploreFailure('invalid');
    final r = await _explore([execute ? 'action' : 'probe', path]);
    if (r.data['DC_VALUE'] != (execute ? 'accepted' : 'ready')) {
      throw const ExploreFailure('incomplete');
    }
  }

  Future<NodeReading> readNode(String path, {String? target}) async {
    final r = await _explore(['read', path, ?target]);
    final value =
        r.data['DC_VALUE'] ?? (throw const ExploreFailure('incomplete'));
    if (path.startsWith(f2fsRoot)) return decodeF2fs(value, r.data);
    if (path == inputBoostPath) {
      return NodeReading(value, policies: BoostPolicy.decode(r.data));
    }
    final ids = r.data['DC_CHOICES'];
    final index = r.data['DC_IFINDEX'];
    final pin = r.data['DC_PIN'];
    final count = r.data['DC_WAKE_COUNT'];
    if (index != null && !RegExp(r'^[1-9][0-9]*$').hasMatch(index)) {
      throw const ExploreFailure('changed_target');
    }
    if (r.data.containsKey('DC_DISKSEQ') ||
        (path.contains('/block/') && path.contains('/queue/')) ||
        path.startsWith('/sys/devices/virtual/bdi/') && path.contains(':')) {
      final seq = r.data['DC_DISKSEQ'];
      if (seq == null || !RegExp(r'^[1-9][0-9]*$').hasMatch(seq)) {
        throw const ExploreFailure('changed_target');
      }
      final active = r.data['DC_ACTIVE'];
      final schedulers = (r.data['DC_SCHEDULERS'] ?? '')
          .replaceAll(RegExp(r'[\[\]]'), '')
          .split(RegExp(r'\s+'))
          .where((v) => v.isNotEmpty)
          .toSet()
          .toList();
      if ((path.endsWith('/scheduler') || path.endsWith('/nr_requests')) &&
          (active == null ||
              !schedulers.contains(active) ||
              (path.endsWith('/scheduler') && active != value))) {
        throw const ExploreFailure('incomplete');
      }
      return NodeReading(
        value,
        diskSeq: seq,
        schedulers: schedulers,
        active: active,
        wakeCount: count,
      );
    }
    final ordered = r.data['DC_ORDERED'] == '1';
    if (ids == null) {
      return NodeReading(
        value,
        ifindex: index,
        orderedQueue: ordered,
        wakeCount: count,
        pin: pin,
        confAll: r.data['DC_CONF_ALL'],
      );
    }
    final global = int.tryParse(r.data['DC_GLOBAL_MASK'] ?? '', radix: 16);
    if (path.endsWith('/cpumask') &&
        (global == null || global <= 0 || global > 0xffffffff)) {
      throw const ExploreFailure('mask_changed');
    }
    final reading = NodeReading(
      value,
      choices: [for (final id in ids.split(',')) int.tryParse(id) ?? -1],
      ifindex: index,
      globalMask: global,
      pin: pin,
      orderedQueue: ordered,
    );
    if (!reading.allows(global == null ? value : '0')) {
      throw const ExploreFailure('mask_changed');
    }
    return reading;
  }

  Future<String> changeNode(
    String path,
    String value,
    String previous, {
    String? target,
  }) async {
    final rules = (await loadIndex()).rules;
    if (!rules.any(
      (rule) =>
          rule.matches(path) && rule.accepts(value) && rule.accepts(previous),
    )) {
      throw const ExploreFailure('invalid');
    }
    final r = await _explore(['write', path, value, previous, ?target]);
    if (r.data['DC_VALUE'] != value) throw const ExploreFailure('verify');
    return value;
  }

  Future<void> toggleLanguage() {
    vi = !vi;
    return _save();
  }

  Future<void> toggleTheme() {
    dark = !dark;
    return _save();
  }

  Future<void> _save() async {
    _notify();
    try {
      await _channel.invokeMethod<void>('save', {'vi': vi, 'dark': dark});
    } on Exception {
      _report('', l('Không lưu được tùy chọn.', 'Could not save preferences.'));
    }
  }

  Future<void> browse(String kind) async {
    if (kind != 'donate' && kind != 'source') return;
    try {
      if (await _channel.invokeMethod<bool>('browse', kind) == true) return;
    } on Exception {
      // Handle a missing activity and an unavailable host the same way.
    }
    _report('', l('Không mở được liên kết.', 'Could not open the link.'));
  }

  Future<void> exportInventory(Uint8List report) {
    if (_disposed || busy) {
      _report('', _message('busy'));
      return Future.value();
    }
    return _enqueue(() async {
      final saved = await _channel.invokeMethod<bool>(
        'exportInventory',
        report,
      );
      _report(
        '',
        saved == true
            ? l('Đã lưu danh sách JSON.', 'Inventory saved.')
            : l('Chưa lưu danh sách.', 'Inventory not saved.'),
      );
    }, exclusive: true);
  }

  Future<void> exportBoot() {
    if (_disposed || busy) return Future.value();
    return _enqueue(() async {
      final saved = await _channel.invokeMethod<bool>('exportBoot');
      if (saved == true) {
        _report(
          _bootFile,
          l(
            'Đã lưu tệp ZIP. Nếu chưa dùng module Toolkit gốc, bạn có thể cài tệp này trong Magisk hoặc KernelSU rồi khởi động lại. Module không tự bật SCX.',
            'ZIP saved. If you do not use the original Toolkit module, install this ZIP in Magisk or KernelSU and reboot. SCX stays off.',
          ),
        );
      } else {
        _report('', l('Chưa lưu tệp ZIP.', 'ZIP not saved.'));
      }
    }, exclusive: true);
  }
}
