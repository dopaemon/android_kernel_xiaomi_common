// SPDX-License-Identifier: GPL-2.0-only
import 'dart:convert';
import 'dart:typed_data' show BytesBuilder;

import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';

/// Source declarations and build evidence never imply a node exists on a phone.
enum Dataset {
  controls,
  sys,
  sysctl,
  proc,
  modules,
  config,
  built,
  packaged,
  source,
  qemu;

  bool get live => index <= config.index;
  bool get paths =>
      this == sys ||
      this == sysctl ||
      this == proc ||
      this == controls ||
      this == qemu;
  String label(bool vi) => switch (this) {
    controls => vi ? 'Tinh chỉnh' : 'Controls',
    sys => '/sys',
    sysctl => '/proc/sys',
    proc => vi ? 'Hãng' : 'Vendor',
    modules => vi ? 'Module đang chạy' : 'Loaded modules',
    config => vi ? 'Cấu hình máy' : 'Device config',
    built => 'Kconfig',
    packaged => vi ? 'Module đã build' : 'Built modules',
    source => vi ? 'Khai báo' : 'Declarations',
    qemu => 'QEMU · ARM64',
  };
}

const inputBoostPath = '/proc/sys/walt/input_boost/input_boost_freq';

class BoostPolicy {
  const BoostPolicy(this.cpus, this.frequencies);
  final List<int> cpus;
  final List<String> frequencies;

  static List<BoostPolicy> decode(Map<String, String> data) {
    final policies = <BoostPolicy>[];
    final seen = <int>{};
    for (final e in data.entries) {
      if (!e.key.startsWith('DC_POLICY_')) continue;
      final parts = e.value.split(':');
      if (parts.length != 2) throw const ExploreFailure('boost_policy');
      final ids = <int>[];
      for (final field in parts.first.trim().split(RegExp(r' +'))) {
        final id = int.tryParse(field);
        if (id == null || id < 0 || id > 7 || !seen.add(id)) {
          throw const ExploreFailure('boost_policy');
        }
        ids.add(id);
      }
      final frequencies = parts.last
          .trim()
          .split(RegExp(r' +'))
          .toSet()
          .toList();
      for (final v in frequencies) {
        final n = int.tryParse(v);
        if (n == null || n <= 0 || n > 5000000 || n.toString() != v) {
          throw const ExploreFailure('boost_policy');
        }
      }
      frequencies.sort((a, b) => int.parse(a).compareTo(int.parse(b)));
      policies.add(BoostPolicy(ids, frequencies));
    }
    if (seen.length != 8) throw const ExploreFailure('boost_policy');
    return policies;
  }
}

/// A mask is editable only with a complete list of choices from this read.
class NodeReading {
  const NodeReading(
    this.value, {
    this.choices = const [],
    this.ifindex,
    this.diskSeq,
    this.schedulers = const [],
    this.active,
    this.globalMask,
    this.orderedQueue = false,
    this.wakeCount,
    this.confAll,
    this.fsState,
    this.policies = const [],
    this.pin,
  });
  final String? wakeCount, pin, confAll, fsState;
  final List<BoostPolicy> policies;
  bool supportsBoost(String raw) {
    final parts = raw.split(' ');
    return parts.length == 8 &&
        policies.isNotEmpty &&
        policies.every(
          (p) => p.cpus.every(
            (cpu) => parts[cpu] == '0' || p.frequencies.contains(parts[cpu]),
          ),
        );
  }

  final int? globalMask;
  final bool orderedQueue;
  final String? diskSeq, active;
  final List<String> schedulers;
  final String? ifindex;
  final String value;
  final List<int> choices;

  int get onlineMask => choices.fold<int>(0, (bits, bit) => bits | (1 << bit));
  String get onlineValue =>
      (int.parse(value, radix: 16) & onlineMask).toRadixString(16);

  bool intersectsGlobal(String value) {
    final bits = int.tryParse(value, radix: 16);
    return bits != null && bits & (globalMask ?? 0) != 0;
  }

  bool allows(String hex) {
    if (choices.isEmpty ||
        choices.length > 32 ||
        choices.any((bit) => bit < 0 || bit >= 32) ||
        choices.toSet().length != choices.length) {
      return false;
    }
    final enabled = int.tryParse(hex, radix: 16);
    final available = choices.fold<int>(0, (bits, bit) => bits | (1 << bit));
    return enabled != null && enabled >= 0 && (enabled & ~available) == 0;
  }
}

class ControlRule {
  ControlRule(List<String> fields)
    : path = fields[0],
      group = fields[1],
      en = fields[2],
      vi = fields[3],
      spec = fields[4],
      unit = fields[5] == '-' ? '' : fields[5],
      source = fields[6];
  final String path, group, en, vi, spec, unit, source;
  bool get variable =>
      path.contains('#') || path.contains('/@/') || path.contains('/**/');
  late final RegExp pattern = _templatePattern();

  RegExp _templatePattern() {
    final parts = path.split('/').map((part) {
      if (part == '**') {
        return r'[a-zA-Z0-9_.:@,+ -]+(?:/[a-zA-Z0-9_.:@,+ -]+)*';
      }
      if (part == '@') {
        if (path.startsWith('/sys/kernel/slab/')) {
          return r'[a-zA-Z0-9_.:@,+ -]+';
        }
        if (path.startsWith('/sys/fs/ext4/') ||
            path.startsWith('/sys/devices/virtual/workqueue/')) {
          return r'[a-zA-Z0-9_.,:-]+';
        }
        if (path.startsWith('/sys/fs/erofs/')) return r'[a-zA-Z0-9_.:-]+';
        if (f2fs) return r'(?!(?:features|tuning)/)[a-zA-Z0-9_.-]+';
        if (path.startsWith('/sys/block/')) return r'sd[a-z]+';
        if (path.contains('/bdi/')) return r'(?:[0-9]+:[0-9]+|mtd-[0-9]+)';
        return r'[a-zA-Z0-9_.-]{1,15}';
      }
      return part.split('#').map(RegExp.escape).join(r'[0-9]+');
    });
    return RegExp('^${parts.join("/")}\$');
  }

  bool matches(String node) {
    if (!variable) return node == path;
    if (node.contains('/../') || node.contains('/./') || node.contains('/@/')) {
      return false;
    }
    if (path.contains('/conf/@/') && node.contains('/conf/all/')) return false;
    if ((path.startsWith('/sys/fs/erofs/') ||
            path.startsWith('/sys/fs/ext4/') ||
            path.startsWith('/sys/devices/virtual/workqueue/')) &&
        node.contains('/features/')) {
      return false;
    }
    return pattern.hasMatch(node);
  }

  bool get f2fs => path.startsWith('/sys/fs/f2fs/@/');
  bool get mask => spec == 'mask32';
  bool get workMask =>
      mask && path.startsWith('/sys/devices/virtual/workqueue/');
  bool get wakeup => path.endsWith('/power/wakeup');
  bool get audioDelay => path.endsWith('/pmdown_time');
  bool get rxQueues => path.endsWith('/xps_rxqs');
  bool get vector => spec.contains(',');
  bool get numeric => !vector && spec.contains(':');
  bool get ordered => path.endsWith('/tcp_rmem') || path.endsWith('/tcp_wmem');
  List<String> get fields => spec.split(',');

  bool accepts(String value) {
    if (mask) return RegExp(r'^(0|[1-9a-f][0-9a-f]{0,7})$').hasMatch(value);
    if (value.length > (vector ? 87 : 64)) return false;
    if (vector) {
      final parts = value.split(' ');
      final bounds = fields;
      if (parts.length != bounds.length) return false;
      var previous = 0;
      for (final (i, part) in parts.indexed) {
        if (bounds[i] == 'ratio') {
          if (const [
            'MAX/1',
            'MAX/2',
            'MAX/4',
            'MAX/5',
            'MAX/10',
          ].contains(part)) {
            continue;
          }
          if (!_inRange(part, '1:1000')) return false;
        } else {
          if (!_inRange(part, bounds[i])) return false;
          if (ordered) {
            final number = int.parse(part);
            if (number < previous) return false;
            previous = number;
          }
        }
      }
      return true;
    }
    if (!numeric) return spec.split('|').contains(value);
    return _inRange(value, spec);
  }

  static bool _inRange(String value, String range) {
    if (!RegExp(r'^(0|-?[1-9][0-9]*)$').hasMatch(value)) return false;
    final number = int.tryParse(value);
    final limits = range.split(':');
    return number != null &&
        number >= int.parse(limits.first) &&
        number <= int.parse(limits.last);
  }

  String name(bool vietnamese) => vietnamese ? vi : en;
}

// Route existing settings to their own typed editor. Never send such
// paths to the generic shell or treat a match as permission to write.
final _editorPatterns = <String, RegExp>{
  'cpu': RegExp(
    r'^(/proc/sys/kernel/sched_(bore|cass_override_vendor)|/proc/sys/walt/(sched_boost|input_boost/(input_boost_ms|sched_boost_on_input))|/sys/devices/system/cpu/cpufreq/policy[0-9]+/(scaling_(governor|min_freq|max_freq)|walt/hispeed_freq))$',
  ),
  'gpu': RegExp(
    r'^/sys/class/kgsl/kgsl-3d0/(min_clock_mhz|max_clock_mhz|devfreq/governor)$',
  ),
  'battery': RegExp(
    r'^/sys/class/qcom-battery/(night_charging|input_suspend)$',
  ),
  'display': RegExp(
    r'^/sys/(class/backlight/panel0-backlight/brightness|devices/virtual/touch/touch_dev/gesture_double_tap_enabled)$',
  ),
  'system': RegExp(
    r'^(/proc/sys/vm/(swappiness|vfs_cache_pressure|dirty_ratio|dirty_background_ratio|dirty_bytes|dirty_background_bytes)|/proc/sys/net/ipv4/tcp_congestion_control|/sys/kernel/mm/lru_gen/enabled|/sys/module/sbalance/parameters/enabled|/sys/module/oom_protect/parameters/(apps|unkillable))$',
  ),
};

String? editorFor(String path) {
  for (final entry in _editorPatterns.entries) {
    if (entry.value.hasMatch(path)) return entry.key;
  }
  return null;
}

// These commands do not expose a setting to read back. Only the live
// sysfs view may request an individual operation after a runtime probe.
enum SlabAction {
  shrink,
  validate;

  static final _node = RegExp(
    r'^/sys/kernel/slab/([a-zA-Z0-9_.:@,+ -]+)/(shrink|validate)$',
  );
  static SlabAction? forPath(String path) {
    final match = _node.firstMatch(path);
    if (match == null || const {'.', '..', '@'}.contains(match[1])) return null;
    return match[2] == 'shrink' ? shrink : validate;
  }

  String title(bool vi) => switch (this) {
    shrink => vi ? 'Thu hồi slab trống' : 'Reclaim empty slabs',
    validate => vi ? 'Kiểm tra cache SLUB' : 'Validate SLUB cache',
  };
  String description(bool vi) => switch (this) {
    shrink =>
      vi
          ? 'Yêu cầu kernel thu hồi các slab trống của riêng cache này. Có thể gây khựng tạm thời. Không đảm bảo giải phóng được bộ nhớ.'
          : 'Ask the kernel to reclaim empty slabs in this cache. This may cause a brief stall. Memory savings are not guaranteed.',
    validate =>
      vi
          ? 'Kiểm tra cấu trúc cache khi đã bật gỡ lỗi SLUB. Có thể gây khựng. Chi tiết lỗi do kernel ghi vào nhật ký.'
          : 'Check this cache with SLUB debugging enabled. This may cause a stall. The kernel logs any errors.',
  };
}

/// A metadata category describes a path, never authorizes a read or write.
enum MetadataGroup {
  event('Sự kiện thiết bị', 'Device events'),
  autosuspend('Tự ngủ', 'Autosuspend'),
  binding('Gắn driver', 'Driver binding'),
  thermal('Quản lý nhiệt', 'Thermal management'),
  kfence('KFENCE', 'KFENCE'),
  adaptive('BQL tự động', 'Adaptive BQL'),
  tx('Hàng đợi truyền', 'Transmit queues'),
  network('Sysctl mạng', 'Network sysctls'),
  backing('Thiết bị lưu trữ', 'Backing devices'),
  block('Hàng đợi I/O', 'Block queues'),
  filesystem('Hệ thống tệp', 'Filesystems'),
  module('Module', 'Modules'),
  other('Khác', 'Other');

  const MetadataGroup(this.vi, this.en);
  final String vi, en;
  String title(bool vietnamese) => vietnamese ? vi : en;

  static MetadataGroup classify(String path) {
    if (path.endsWith('/uevent')) return event;
    if (path.endsWith('/power/autosuspend_delay_ms')) return autosuspend;
    if (path.endsWith('/driver_override')) return binding;
    if (path.startsWith('/sys/devices/virtual/thermal/')) return thermal;
    if (path.startsWith('/sys/kernel/slab/') && path.endsWith('/skip_kfence')) {
      return kfence;
    }
    if (path.endsWith('/byte_queue_limits/limit')) return adaptive;
    if (path.contains('/queues/tx-') &&
        (path.endsWith('/tx_maxrate') ||
            path.endsWith('/xps_cpus') ||
            path.endsWith('/xps_rxqs'))) {
      return tx;
    }
    if (path.startsWith('/proc/sys/net/')) return network;
    if (path.startsWith('/sys/devices/virtual/bdi/')) return backing;
    if (path.contains('/block/') && path.contains('/queue/')) return block;
    if (path.startsWith('/sys/fs/')) return filesystem;
    if (path.startsWith('/sys/module/')) return module;
    return other;
  }
}

enum DelayStatus { unchecked, ready, outside, unavailable }

class DelayScan {
  const DelayScan(this.status, this.partial);
  final Map<String, DelayStatus> status;
  final bool partial;

  static DelayScan parse(String output, bool partial) {
    final result = <String, DelayStatus>{};
    for (final line in const LineSplitter().convert(output)) {
      final fields = line.split('\t');
      if (fields.length != 2 || result.containsKey(fields.last)) {
        throw const ExploreFailure('incomplete');
      }
      result[fields.last] = switch (fields.first) {
        'ready' => DelayStatus.ready,
        'outside' => DelayStatus.outside,
        'unavailable' => DelayStatus.unavailable,
        _ => throw const ExploreFailure('incomplete'),
      };
    }
    return DelayScan(result, partial);
  }
}

class EntryData {
  const EntryData(
    this.name,
    this.detail,
    this.tag, {
    this.rule,
    this.alias,
    this.preciseRatio,
    this.neighborPeer,
    this.delayRule,
    this.delayStatus,
    this.writable = false,
  });
  final String name, detail, tag;
  final ControlRule? rule;
  final String? alias;
  // A BDI byte count or integer ratio is a lossy view of its fine ratio.
  // Keep the original path in exports. Only the exact sibling is editable.
  final String? preciseRatio;
  final String? neighborPeer;
  final ControlRule? delayRule;
  final DelayStatus? delayStatus;

  EntryData withDelayStatus(DelayStatus status) {
    final candidate = delayRule;
    if (candidate == null) return this;
    return EntryData(
      name,
      detail,
      tag,
      writable: writable,
      delayRule: candidate,
      delayStatus: status,
      rule: status == DelayStatus.ready ? candidate : null,
    );
  }

  String? get linkedPath => preciseRatio ?? neighborPeer;
  String get controlPath => linkedPath ?? alias ?? name;
  String? get powerDevice {
    if (name == rule?.path || rule == null) return null;
    if (rule!.wakeup ||
        rule!.path == '/sys/devices/**/power/control' ||
        rule!.path == '/sys/devices/**/power/async' ||
        rule!.path == '/sys/devices/**/power/autosuspend_delay_ms') {
      return name.split('/power/').first.split('/').last;
    }
    if (rule!.audioDelay || rule!.workMask) {
      return name.split('/').reversed.elementAt(1);
    }
    return null;
  }

  bool get protectedWake =>
      rule?.wakeup == true &&
      RegExp(
        'pwrkey|powerkey|power-key|gpio_keys|gpio-keys|alarmtimer|rtc|pon_hlos|pl031',
      ).hasMatch(name.toLowerCase());

  String? get diskName {
    if (rule == null ||
        !controlPath.contains('/queue/') ||
        !controlPath.contains('/block/') ||
        name == rule!.path) {
      return null;
    }
    return controlPath.split('/queue/').first.split('/').last;
  }

  MetadataGroup? get metadataGroup =>
      writable && readable && !hasEditor && action == null
      ? MetadataGroup.classify(name)
      : null;
  String? get editorGroup =>
      rule?.group ?? (hasEditor ? editorFor(controlPath) : null);

  String? get interfaceName {
    if (rule?.path.contains('/conf/@/') != true || name == rule!.path) {
      return null;
    }
    return name.split('/').reversed.elementAt(1);
  }

  String? get queueLabel {
    if (rule?.path.contains('/net/@/queues/') != true || name == rule!.path) {
      return null;
    }
    final parts = name.split('/');
    final i = parts.lastIndexOf('queues');
    return '${parts[i - 1]} · ${parts[i + 1]}';
  }

  String? get target => alias == null ? null : name;
  String get displayPath => linkedPath != null
      ? '$name\n→ $linkedPath'
      : alias == null
      ? name
      : '$alias\n$name';
  final bool writable;
  bool get readable => ((int.tryParse(tag, radix: 8) ?? 0) & 0x124) != 0;
  SlabAction? get action =>
      writable && readable ? SlabAction.forPath(name) : null;
  bool get hasEditor =>
      writable && readable && (rule != null || editorFor(controlPath) != null);
  bool contains(String needle) =>
      needle.isEmpty ||
      name.toLowerCase().contains(needle) ||
      (alias?.toLowerCase().contains(needle) ?? false) ||
      detail.toLowerCase().contains(needle) ||
      tag.toLowerCase().contains(needle) ||
      (rule != null &&
          ('${rule!.vi} ${rule!.en} ${rule!.group} ${rule!.path}')
              .toLowerCase()
              .contains(needle));
}

class KernelIndex {
  KernelIndex(this.revision, this.sourceRevision, this.rules, this.datasets);
  final String revision, sourceRevision;

  String revisionFor(Dataset dataset) =>
      dataset == Dataset.source ? sourceRevision : revision;
  final List<ControlRule> rules;
  final Map<Dataset, List<EntryData>> datasets;

  static Future<KernelIndex> load(String registry) async {
    final raw = await rootBundle.loadString('assets/kernel.json');
    final snapshot = await rootBundle.loadString('assets/qemu.tsv');
    final scanned = await rootBundle.loadString('assets/qemu-controls.tsv');
    return compute(decodeWithSnapshot, (raw, registry, snapshot, scanned));
  }

  static KernelIndex decodeWithSnapshot(
    (String, String, String, String) input,
  ) {
    final catalog = decode((input.$1, input.$2));
    final supported = const LineSplitter().convert(input.$4).toSet();
    catalog.datasets[Dataset.qemu] = parseLive((
      Dataset.qemu,
      input.$3,
      catalog.rules,
    ), scanned: supported);
    return catalog;
  }

  static KernelIndex decode((String, String) input) {
    final catalog = jsonDecode(input.$1) as Map<String, dynamic>;
    final rules = <ControlRule>[];
    for (final line in const LineSplitter().convert(input.$2)) {
      if (line.isEmpty || line.startsWith('#')) continue;
      final f = line.split('\t');
      if (f.length != 7 || !f.first.startsWith('/')) {
        throw const FormatException('Invalid control registry');
      }
      rules.add(ControlRule(f));
    }
    final config = catalog['config'] as Map<String, dynamic>;
    final modules = catalog['modules'] as List;
    final declarations = catalog['interfaces'] as List;
    return KernelIndex(
      catalog['revision'],
      catalog['source_revision'] ?? catalog['revision'],
      rules,
      {
        Dataset.built: [
          for (final e in config.entries) EntryData(e.key, '', e.value),
        ],
        Dataset.packaged: [
          for (final path in modules)
            EntryData(path.split('/').last, path, 'ko'),
        ],
        Dataset.source: [
          for (final r in declarations)
            EntryData(r[2], r[0], r[1] + (r[3] == '' ? '' : ' · ${r[3]}')),
        ],
      },
    );
  }

  List<EntryData> get templates => [
    for (final r in rules) EntryData(r.path, r.source, r.group, rule: r),
  ];

  static List<EntryData> parseLive(
    (Dataset, String, List<ControlRule>) input, {
    Set<String>? scanned,
  }) {
    final (dataset, raw, rules) = input;
    final list = <EntryData>[];
    final exact = {
      for (final rule in rules)
        if (!rule.variable) rule.path: rule,
    };
    final dynamicRules = <String, List<ControlRule>>{};
    for (final rule in rules.where((r) => r.variable)) {
      final key = rule.path.split('/').last;
      dynamicRules
          .putIfAbsent(key.contains('#') ? '*' : key, () => [])
          .add(rule);
    }
    final deviceParents = <String>{};
    final workqueues = <String>{};
    final f2fsVolumes = <String>{};
    final powerEvidence = <String>{};
    final byteQueues = <String>{};
    final netEvidence = <String>{};
    final fineRatios = <String>{};
    const peerNames = {
      'unres_qlen': 'unres_qlen_bytes',
      'base_reachable_time': 'base_reachable_time_ms',
      'retrans_time': 'retrans_time_ms',
    };
    final neighborPeers = <String>{};
    if (dataset == Dataset.sysctl || dataset == Dataset.qemu) {
      for (final line in const LineSplitter().convert(raw)) {
        if (!line.contains('/neigh/') ||
            (scanned != null && !scanned.contains(line))) {
          continue;
        }
        final f = line.split('\t');
        if (f.length != 2 || !peerNames.containsValue(f[1].split('/').last)) {
          continue;
        }
        final bits = int.tryParse(f[0], radix: 8) ?? 0;
        if (bits & 0x124 != 0 && bits & 0x92 != 0) neighborPeers.add(f[1]);
      }
    }
    if (dataset == Dataset.sys || dataset == Dataset.qemu) {
      final features = RegExp(r'^[0-7]{1,4}\t(/sys/fs/f2fs/[^/]+)/features$');
      for (final line in const LineSplitter().convert(raw)) {
        if (line.endsWith('/features')) {
          final match = features.firstMatch(line);
          if (match != null) f2fsVolumes.add(match[1]!);
        }
        if (line.endsWith('_ratio_fine') &&
            line.contains('/sys/devices/virtual/bdi/')) {
          final f = line.split('\t');
          if (f.length == 2 && (scanned == null || scanned.contains(line))) {
            final bits = int.tryParse(f[0], radix: 8) ?? 0;
            if (bits & 0x124 != 0 && bits & 0x92 != 0) fineRatios.add(f[1]);
          }
        }
        if (line.endsWith('/ifindex') ||
            line.endsWith('/queues/tx-1/xps_cpus') ||
            line.endsWith('/queues/tx-1/xps_rxqs')) {
          netEvidence.add(line.substring(line.indexOf('\t') + 1));
        }
        if (line.endsWith('/byte_queue_limits/inflight')) {
          byteQueues.add(
            line.substring(line.indexOf('\t') + 1, line.lastIndexOf('/')),
          );
        }
        if (line.endsWith('/power/wakeup_count') ||
            line.endsWith('/dapm_widget') ||
            line.endsWith('/max_active')) {
          powerEvidence.add(line.substring(line.indexOf('\t') + 1));
        }
        if (line.endsWith('/per_cpu')) {
          workqueues.add(
            line.substring(line.indexOf('\t') + 1, line.length - 8),
          );
        }
        if (line.endsWith('/uevent')) {
          deviceParents.add(
            line.substring(line.indexOf('\t') + 1, line.length - 7),
          );
        }
      }
    }
    for (final line in const LineSplitter().convert(raw)) {
      if (dataset == Dataset.config) {
        final i = line.indexOf('=');
        if (i > 0 && line.startsWith('CONFIG_')) {
          list.add(EntryData(line.substring(0, i), '', line.substring(i + 1)));
        }
        continue;
      }
      final f = line.split('\t');
      if (dataset == Dataset.modules) {
        if (f.length == 3) list.add(EntryData(f[0], '${f[1]} B', '× ${f[2]}'));
        continue;
      }
      if ((f.length != 2 &&
              !((dataset == Dataset.sys || dataset == Dataset.controls) &&
                  f.length == 3)) ||
          !f[1].startsWith('/')) {
        continue;
      }
      final mode = int.tryParse(f.first, radix: 8);
      if (mode == null) continue;
      final node = f[1];
      final name = node.substring(node.lastIndexOf('/') + 1);
      // Only attach kernel-provided aliases from the same live scan.
      // A pinned physical target is checked again before every read/write.
      final alias =
          f.length == 3 &&
              node.startsWith('/sys/devices/') &&
              (f[2].startsWith('/sys/class/') ||
                  f[2].startsWith('/sys/block/')) &&
              f[2].endsWith('/$name') &&
              !f[2].split('/').skip(1).any(const {'', '.', '..'}.contains)
          ? f[2]
          : null;
      String? preciseRatio;
      if (alias == null &&
          node.startsWith('/sys/devices/virtual/bdi/') &&
          const {
            'min_ratio',
            'min_bytes',
            'max_ratio',
            'max_bytes',
          }.contains(name)) {
        final sibling =
            '${node.substring(0, node.lastIndexOf('/') + 1)}${name.substring(0, 3)}_ratio_fine';
        if (fineRatios.contains(sibling)) preciseRatio = sibling;
      }
      String? neighborPeer;
      final modern = peerNames[name];
      if (modern != null &&
          alias == null &&
          mode & 0x124 != 0 &&
          mode & 0x92 != 0 &&
          node.contains('/neigh/')) {
        final sibling =
            '${node.substring(0, node.lastIndexOf('/') + 1)}$modern';
        if (neighborPeers.contains(sibling)) neighborPeer = sibling;
      }
      final lookup = preciseRatio ?? neighborPeer ?? alias ?? node;
      ControlRule? rule = exact[lookup];
      if (rule == null) {
        for (final possible in [
          dynamicRules[lookup == node ? name : lookup.split('/').last],
          dynamicRules['*'],
        ]) {
          if (possible == null) continue;
          for (final candidate in possible) {
            if (candidate.f2fs &&
                dataset != Dataset.controls &&
                !f2fsVolumes.contains(
                  node.substring(0, node.lastIndexOf('/')),
                )) {
              continue;
            }
            if (candidate.matches(lookup)) {
              rule = candidate;
              break;
            }
          }
          if (rule != null) break;
        }
      }
      if (dataset != Dataset.controls &&
          rule != null &&
          rule.path.contains('/**/')) {
        final queue = rule.path.contains('/net/@/queues/');
        final bql = rule.path.contains('/byte_queue_limits/');
        final parent = node.substring(
          0,
          node.lastIndexOf(
            queue
                ? '/queues/'
                : rule.audioDelay
                ? '/'
                : '/power/',
          ),
        );
        if (!deviceParents.contains(parent) ||
            (rule.audioDelay &&
                !powerEvidence.contains('$parent/dapm_widget')) ||
            (rule.wakeup &&
                !powerEvidence.contains('$parent/power/wakeup_count')) ||
            (queue && !bql && !netEvidence.contains('$parent/ifindex')) ||
            (queue &&
                name.startsWith('xps_') &&
                !netEvidence.contains('$parent/queues/tx-1/$name')) ||
            (bql &&
                !byteQueues.contains(
                  node.substring(0, node.lastIndexOf('/')),
                ))) {
          rule = null;
        }
      }
      if (dataset != Dataset.controls &&
          rule != null &&
          rule.path.startsWith('/sys/devices/virtual/workqueue/@/') &&
          (!workqueues.contains(node.substring(0, node.lastIndexOf('/'))) ||
              (rule.workMask &&
                  !powerEvidence.contains(
                    '${node.substring(0, node.lastIndexOf("/"))}/max_active',
                  )))) {
        rule = null;
      }
      // Preserve the vetted candidate separately. An ordinary sys scan
      // does not open the attribute and must not grant an editor.
      final delayRule =
          dataset == Dataset.sys &&
              alias == null &&
              name == 'autosuspend_delay_ms' &&
              mode & 0x124 != 0 &&
              mode & 0x92 != 0
          ? rule
          : null;
      if (rule != null &&
          ((dataset == Dataset.qemu &&
                  preciseRatio == null &&
                  neighborPeer == null &&
                  scanned?.contains(line) != true) ||
              (dataset == Dataset.sys && name == 'autosuspend_delay_ms'))) {
        rule = null;
      }
      list.add(
        EntryData(
          node,
          name,
          f.first,
          alias: alias,
          preciseRatio: rule == null ? null : preciseRatio,
          neighborPeer: rule == null ? null : neighborPeer,
          delayRule: delayRule,
          delayStatus: delayRule == null ? null : DelayStatus.unchecked,
          rule: rule,
          writable: mode & 0x92 != 0,
        ),
      );
    }
    list.sort((a, b) => a.name.compareTo(b.name));
    return list;
  }
}

class ScanResult {
  const ScanResult(this.items, this.partial);
  final List<EntryData> items;
  final bool partial;
}

class ExploreFailure implements Exception {
  const ExploreFailure(this.code);
  final String code;
  @override
  String toString() => code;
}

// Path exports contain names and modes only. Do not include node contents or shell diagnostics.
typedef ReportInput = ({
  Dataset dataset,
  String revision,
  bool device,
  bool partial,
  int total,
  List<EntryData> rows,
});

Uint8List encodeReport(ReportInput input) {
  final paths = input.dataset.paths;
  final templates = input.dataset == Dataset.controls && !input.device;
  final metadata = <String, Object>{
    'dataset': input.dataset.name,
    'origin': input.dataset == Dataset.qemu
        ? 'qemu'
        : input.device
        ? 'device'
        : templates
        ? 'templates'
        : 'reference',
    if (!input.device && !templates) 'revision': input.revision,
    'partial': input.partial,
    'available': input.total,
    'exported': input.rows.length,
    if (input.device &&
        (input.dataset == Dataset.sys || input.dataset == Dataset.controls) &&
        input.rows.any((e) => e.alias != null))
      'aliases': {
        for (final row in input.rows)
          if (row.alias != null) row.name: row.alias!,
      },
    'columns': paths
        ? [templates ? 'template' : 'path', templates ? 'group' : 'mode']
        : ['name', 'detail', 'tag'],
  };
  final bytes = BytesBuilder(copy: false);
  final sink = utf8.encoder.startChunkedConversion(
    ByteConversionSink.withCallback(bytes.add),
  );
  sink.add(jsonEncode(metadata).replaceFirst(RegExp(r'}$'), ',"rows":['));
  for (final (i, row) in input.rows.indexed) {
    if (i > 0) sink.add(',');
    sink.add(jsonEncode([row.name, if (!paths) row.detail, row.tag]));
  }
  sink.add(']}');
  sink.close();
  return bytes.takeBytes();
}
