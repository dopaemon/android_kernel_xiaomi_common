// SPDX-License-Identifier: GPL-2.0-only
import 'package:flutter/material.dart';
import 'package:lucide_icons_flutter/lucide_icons.dart';

import 'console.dart';
import 'explorer.dart';
import 'f2fs_settings.dart';
import 'parts.dart';
import 'writeback.dart';

Widget tuningPage(BuildContext context, Console c, void Function(String) go) {
  final page = _Tuning(context, c, go);
  return Column(
    crossAxisAlignment: CrossAxisAlignment.stretch,
    mainAxisSize: MainAxisSize.min,
    children: switch (c.page) {
      'cpu' => page.cpu(),
      'gpu' => page.gpu(),
      'display' => page.display(),
      'battery' => page.battery(),
      'system' => page.system(),
      'info' => page.info(),
      _ => const <Widget>[],
    },
  );
}

class _Tuning {
  _Tuning(this.context, this.c, this.go);

  final BuildContext context;
  final Console c;
  final void Function(String) go;

  String t(String key) => c.t(key);
  String d(String key) => c.d(key);
  String l(String vi, String en) => c.l(vi, en);
  bool get canWrite => c.root && !c.busy;

  Future<void> write(String path, String value) => c.send([
    'set',
    path,
    value,
    if (path.endsWith('/input_suspend')) 'nopersist',
  ]);

  Future<void> ask(String title, String message, List<String> args) async {
    if (await confirm(context, c, title, message)) {
      await c.send(args);
    }
  }

  Widget choice(
    String title,
    String help,
    String current,
    Map<String, String> options,
    Future<void> Function(String) apply, {
    String? hint,
    String? value,
  }) {
    return Entry(
      title,
      value: value ?? options[current] ?? current,
      hint: hint,
      onHelp: () => explain(context, c, help),
      onTap: !canWrite || options.isEmpty
          ? null
          : () async {
              final result = await pick(context, title, options, current);
              if (result != null) await apply(result);
            },
    );
  }

  Widget select(
    String label,
    String help,
    String key,
    String path,
    List<String> values, {
    String unit = '',
  }) {
    final cur = bracket(d(key));
    return choice(
      t(label),
      help,
      cur,
      {for (final s in values) s: '$s$unit'},
      (value) async {
        if (path.startsWith('/sys/block/sd*/') &&
            !await confirm(
              context,
              c,
              t(label),
              l(
                'Áp dụng $value$unit cho tất cả ổ sd*. Mở Khám phá kernel để chỉnh riêng từng ổ.',
                'Apply $value$unit to all sd* disks. Open Kernel explorer to change one disk.',
              ),
            )) {
          return;
        }
        await write(path, value);
      },
      hint: path.startsWith('/sys/block/sd*/')
          ? l(
              'Tất cả ổ sd* · hiển thị ổ đầu tiên',
              'All sd* disks · showing the first',
            )
          : null,
      value: '$cur$unit',
    );
  }

  List<String> numbers(String key) =>
      c.words(d(key)).where((s) => (int.tryParse(s) ?? 0) > 0).toSet().toList()
        ..sort((a, b) => int.parse(a).compareTo(int.parse(b)));

  Widget frequency(
    String label,
    String help,
    String key,
    String path,
    String list, {
    int scale = 1000,
  }) {
    return choice(
      t(label),
      help,
      d(key),
      {
        for (final s in numbers(list))
          s: '${(int.parse(s) / scale).round()} MHz',
      },
      (value) => write(path, value),
      value: c.show(key, scale, 0, ' MHz'),
    );
  }

  Widget flag(
    String title,
    String help,
    String key,
    String path, {
    String yes = '1',
    String no = '0',
    String? hint,
  }) {
    final raw = d(key);
    final on =
        raw == yes ||
        (yes == 'Y' && raw == '1') ||
        (yes == 'y' && !RegExp(r'^(0x0+|0|n|N)$').hasMatch(raw));
    return Entry(
      title,
      toggle: on,
      hint: hint,
      onHelp: () => explain(context, c, help),
      onTap: !canWrite
          ? null
          : () async {
              final warning = switch (key) {
                'gpu.throttle' when on => l(
                  'Tắt giới hạn nhiệt có thể khiến GPU quá nóng. Bạn muốn tiếp tục?',
                  'Disabling thermal limits may overheat the GPU. Continue?',
                ),
                'bat.suspend' when !on => l(
                  'Máy sẽ ngừng nhận điện cho đến khi bạn bật lại hoặc khởi động lại máy.',
                  'Pause input power until resumed or rebooted.',
                ),
                _ => null,
              };
              if (warning == null ||
                  await confirm(context, c, title, warning)) {
                await write(path, on ? no : yes);
              }
            },
    );
  }

  Widget edit(
    String title,
    String help,
    String key,
    String path,
    int? min,
    int max,
  ) {
    return Entry(
      title,
      value: c.value(key),
      onHelp: () => explain(context, c, help),
      onTap: !canWrite
          ? null
          : () async {
              final value = await _editor(context, c, title, d(key), min, max);
              if (value != null) await write(path, value);
            },
    );
  }

  List<Widget> cpu() {
    final policies = <int>[
      for (var i = 0; i < 256; i++)
        if (c.has('cpu.$i.path')) i,
    ];
    const input = '/proc/sys/walt/input_boost';
    final boosts = [
      if (c.has('walt.boost'))
        choice(t('boost'), 'boost', d('walt.boost'), {
          for (var i = 0; i < 4; i++) '$i': t('b$i'),
        }, (value) => write('/proc/sys/walt/sched_boost', value)),
      if (c.has('walt.ibms'))
        edit(
          '${t('ibms')} (ms)',
          'inputboost',
          'walt.ibms',
          '$input/input_boost_ms',
          0,
          5000,
        ),
      if (c.has('walt.ibon'))
        flag(
          t('ibon'),
          'inputboost',
          'walt.ibon',
          '$input/sched_boost_on_input',
        ),
      if (c.has('cass'))
        flag(
          'CASS',
          'cass',
          'cass',
          '/proc/sys/kernel/sched_cass_override_vendor',
          hint: t('cassD'),
        ),
      if (c.has('bore'))
        flag(
          'BORE',
          'bore',
          'bore',
          '/proc/sys/kernel/sched_bore',
          hint: t('boreD'),
        ),
    ];
    return [
      Panel(
        children: [
          Entry(
            t('sched'),
            icon: LucideIcons.activity,
            hint: c.scxName,
            onTap: () => go('scx'),
          ),
          Entry(
            'GPU',
            icon: LucideIcons.gpu,
            hint: c.has('gpu.model')
                ? d('gpu.model')
                : l('Điều chỉnh đồ họa', 'Graphics controls'),
            onTap: () => go('gpu'),
          ),
        ],
      ),
      Section('CPU', icon: LucideIcons.cpu),
      for (final i in policies) cluster(i),
      if (policies.isEmpty) ...[
        Panel(
          children: [
            Entry(t('soc'), value: c.value('info.soc')),
            Entry(l('Số nhân', 'Cores'), value: c.value('irq.ncpu')),
          ],
        ),
        Note(
          c.root
              ? t('none')
              : l(
                  'Kết nối root để xem xung nhịp và governor của từng cụm CPU.',
                  'Connect to inspect per-cluster clocks and governors.',
                ),
        ),
      ],
      if (boosts.isNotEmpty) ...[
        Section(t('sched'), icon: LucideIcons.gauge),
        Panel(children: boosts),
      ],
    ];
  }

  Widget cluster(int i) {
    final id = 'cpu.$i';
    final path = d('$id.path');
    final cores = c.words(d('$id.cpus')).join(', ');
    return Panel(
      children: [
        Entry(
          cores.isEmpty ? '${t('cluster')} $i' : 'CPU $cores',
          value: c.show('$id.cur', 1000, 0, ' MHz'),
        ),
        if (c.has('$id.gov'))
          select(
            'gov',
            'gov',
            '$id.gov',
            '$path/scaling_governor',
            c.words(d('$id.govs')),
          ),
        for (final limit in ['min', 'max'])
          if (c.has('$id.$limit'))
            frequency(
              limit,
              'cpufreq',
              '$id.$limit',
              '$path/scaling_${limit}_freq',
              '$id.freqs',
            ),
        if (c.has('$id.hs'))
          frequency(
            'hispeed',
            'hispeed',
            '$id.hs',
            '$path/walt/hispeed_freq',
            '$id.freqs',
          ),
      ],
    );
  }

  List<Widget> gpu() {
    const path = '/sys/class/kgsl/kgsl-3d0';
    final controls = [
      if (c.has('gpu.gov') &&
          (c.words(d('gpu.govs')).length < 2 ||
              d('gpu.gov') == 'msm-adreno-tz'))
        Entry(
          t('gov'),
          value: d('gpu.gov'),
          hint: l('Driver cố định', 'Fixed by driver'),
        )
      else if (c.has('gpu.gov'))
        select(
          'gov',
          'gpugov',
          'gpu.gov',
          '$path/devfreq/governor',
          c.words(d('gpu.govs')),
        ),
      for (final limit in ['min', 'max'])
        if (c.has('gpu.$limit'))
          frequency(
            limit,
            'gpufreq',
            'gpu.$limit',
            '$path/${limit}_clock_mhz',
            'gpu.freqs',
            scale: 1,
          ),
      if (c.has('gpu.throttle') &&
          RegExp(
            r'(^|[^0-9])540([vV][0-9]+)?($|[^0-9])',
          ).hasMatch(d('gpu.model')))
        flag(t('throttle'), 'throttle', 'gpu.throttle', '$path/throttling'),
    ];
    if (controls.isEmpty && !c.has('gpu.model') && !c.has('gpu.clk')) {
      return [
        Panel(
          children: [
            Entry(t('soc'), value: c.value('info.soc')),
            Entry(
              'KGSL',
              value: c.root ? t('none') : l('Chưa kết nối', 'Not connected'),
            ),
          ],
        ),
        Note(
          l(
            'Các tùy chọn xung nhịp, governor và nhiệt độ cần trình điều khiển Adreno hỗ trợ.',
            'Clock, governor and temperature controls require a supported Adreno driver.',
          ),
        ),
      ];
    }
    final busy = RegExp(r'\d+(?:\.\d+)?').firstMatch(d('gpu.busy'))?.group(0);
    return [
      if (c.has('gpu.model')) Section(d('gpu.model'), icon: LucideIcons.gpu),
      Metrics([
        (t('cur'), c.show('gpu.clk', 1e6, 0, ' MHz')),
        (t('busy'), busy == null ? '—' : '$busy%'),
        (
          t('temp'),
          c.show('gpu.temp', c.n('gpu.temp') > 1000 ? 1000 : 1, 0, ' °C'),
        ),
      ]),
      if (controls.isNotEmpty) Panel(children: controls),
    ];
  }

  List<Widget> display() {
    final rates = numbers('display.rates');
    final force = d('display.force') == '1';
    final boot = d('meta.boot') == '1';
    final max = c.n('bl.max');
    return [
      Metrics([
        (t('cur'), c.value('display.current', ' Hz')),
        (t('supported'), rates.isEmpty ? '—' : "${rates.join(' / ')} Hz"),
      ]),
      Section(t('mode'), icon: LucideIcons.monitor),
      Panel(
        children: [
          for (final mode in ['auto', 'dynamic', 'fixed'])
            rateEntry(mode, rates),
        ],
      ),
      if (c.root && c.has('display.force'))
        Panel(
          children: [
            Entry(
              t('forceT'),
              toggle: force,
              hint: !boot
                  ? l(
                      'Cần cài module DoraCore Toolkit Boot.',
                      'Requires the DoraCore Toolkit Boot module.',
                    )
                  : d('display.force') == d('display.forcelive')
                  ? t('forceTip')
                  : t('reboot'),
              onHelp: () => explain(context, c, 'force'),
              onTap: !canWrite || (!force && !boot)
                  ? null
                  : () => ask(t('forceT'), '${t('forceD')} · ${t('reboot')}', [
                      'force',
                      force ? 'off' : 'on',
                    ]),
            ),
          ],
        ),
      if (c.root && max > 0) ...[
        Section(t('bright'), icon: LucideIcons.sun),
        Panel(
          children: [
            Entry(
              t('manual'),
              hint: "${c.value('bl.cur')} / $max",
              value: c.has('bl.cur')
                  ? "${(100 * c.n('bl.cur') / max).round()}%"
                  : '—',
              onHelp: () => explain(context, c, 'bright'),
              onTap: canWrite ? () => brightness(max) : null,
            ),
            Entry(
              t('autoB'),
              value: c.has('bl.auto')
                  ? t(d('bl.auto') == '1' ? 'on' : 'off')
                  : '—',
            ),
            if (c.has('bl.dbv')) Entry('DBV', value: d('bl.dbv')),
            if (c.has('bl.nits'))
              Entry(t('peak'), value: c.value('bl.nits', ' nits')),
          ],
        ),
      ],
      if (c.root && c.has('touch.dt')) ...[
        Section(t('touch'), icon: LucideIcons.hand),
        Panel(
          children: [
            flag(
              t('dt2w'),
              'dt2w',
              'touch.dt',
              '/sys/devices/virtual/touch/touch_dev/gesture_double_tap_enabled',
            ),
          ],
        ),
      ],
    ];
  }

  Widget rateEntry(String mode, List<String> rates) {
    final selected = c.root && d('display.mode') == mode;
    final hint = !selected || mode == 'auto'
        ? t('${mode}D')
        : mode == 'fixed'
        ? c.value('display.min', ' Hz')
        : "${d('display.min')} – ${d('display.max')} Hz";
    return Entry(
      t(mode),
      hint: hint,
      value: selected ? '✓' : null,
      onHelp: () => explain(context, c, 'refresh'),
      onTap: !canWrite || (mode != 'auto' && rates.isEmpty)
          ? null
          : () => changeRate(mode, rates),
    );
  }

  Future<void> changeRate(String mode, List<String> rates) async {
    if (mode == 'auto') {
      return ask(
        t(mode),
        l('Xóa giới hạn tần số quét?', 'Remove refresh limits?'),
        ['display', 'auto'],
      );
    }
    if (mode == 'fixed') {
      final result = await pick(context, t('pick'), {
        for (final s in rates) s: '$s Hz',
      }, d('display.max'));
      if (result != null) await c.send(['display', 'fixed', result]);
      return;
    }
    var low = rates.contains(d('display.min')) ? d('display.min') : rates.first;
    var high = rates.contains(d('display.max')) ? d('display.max') : rates.last;
    final accepted = await _dialog(context, c, t('dynamic'), (update) {
      final valid = int.parse(low) <= int.parse(high);
      return (
        Column(
          mainAxisSize: MainAxisSize.min,
          children: [
            for (final min in [true, false])
              DropdownButtonFormField<String>(
                initialValue: min ? low : high,
                decoration: InputDecoration(
                  labelText: t(min ? 'rmin' : 'rmax'),
                  errorText: !min && !valid
                      ? l(
                          'Mức tối thiểu vượt mức tối đa.',
                          'Minimum exceeds maximum.',
                        )
                      : null,
                ),
                items: [
                  for (final s in rates)
                    DropdownMenuItem(value: s, child: Text('$s Hz')),
                ],
                onChanged: (value) {
                  if (value != null) {
                    update(() {
                      if (min) {
                        low = value;
                      } else {
                        high = value;
                      }
                    });
                  }
                },
              ),
          ],
        ),
        valid,
      );
    });
    if (accepted) await c.send(['display', 'dynamic', low, high]);
  }

  Future<void> brightness(int max) async {
    var level = c.n('bl.cur').clamp(1, max).toInt();
    final accepted = await _dialog(
      context,
      c,
      t('bright'),
      (update) => (
        Column(
          mainAxisSize: MainAxisSize.min,
          children: [
            Text(
              l(
                'Thao tác này sẽ tắt độ sáng tự động.',
                'This turns off automatic brightness.',
              ),
            ),
            const SizedBox(height: 16),
            Text(
              '$level / $max',
              style: Theme.of(context).textTheme.titleMedium,
            ),
            Slider(
              min: 1,
              max: max.toDouble(),
              value: level.toDouble(),
              onChanged: (value) => update(() => level = value.round()),
            ),
          ],
        ),
        true,
      ),
    );
    if (accepted) await c.send(['bright', '$level']);
  }

  List<Widget> battery() {
    final status = c.vi
        ? switch (d('bat.status')) {
            'Charging' => 'Đang sạc',
            'Discharging' => 'Đang dùng pin',
            'Not charging' => 'Không sạc',
            'Full' => 'Đầy',
            _ => c.value('bat.status'),
          }
        : c.value('bat.status');
    final watt = c.n('bat.curr').abs() * c.n('bat.volt') / 1e12;
    final charging = [
      if (c.has('bat.night'))
        flag(
          t('night'),
          'night',
          'bat.night',
          '/sys/class/qcom-battery/night_charging',
          hint: t('nightD'),
        ),
      if (c.has('bat.suspend'))
        flag(
          t('suspend'),
          'suspend',
          'bat.suspend',
          '/sys/class/qcom-battery/input_suspend',
          hint: t('suspendD'),
        ),
    ];
    return [
      Metrics([
        (t('battery'), c.value('bat.cap', '%')),
        (t('temp'), c.show('bat.temp', 10, 1, ' °C')),
        (t('volt'), c.show('bat.volt', 1e6, 2, ' V')),
      ]),
      Panel(
        children: [
          Entry(t('status'), value: status),
          Entry(t('curr'), value: c.show('bat.curr', 1000, 0, ' mA')),
          Entry(
            t('power'),
            value: c.has('bat.curr') && c.has('bat.volt')
                ? '${watt.toStringAsFixed(1)} W'
                : '—',
          ),
          if (c.has('bat.health')) Entry(t('health'), value: d('bat.health')),
          if (c.has('bat.cycle')) Entry(t('cycle'), value: d('bat.cycle')),
          if (c.has('bat.soh') || (c.has('bat.full') && c.n('bat.design') > 0))
            Entry(
              t('soh'),
              value: c.has('bat.soh')
                  ? c.value('bat.soh', '%')
                  : "${(100 * c.n('bat.full') / c.n('bat.design')).round()}%",
            ),
          if (c.has('bat.qc')) Entry(t('qc'), value: d('bat.qc')),
          Entry(
            l('Cách đọc chỉ số pin', 'About battery readings'),
            icon: LucideIcons.info,
            onTap: () => explain(context, c, 'batstats'),
          ),
        ],
      ),
      Section(t('charging'), icon: LucideIcons.batteryCharging),
      if (charging.isEmpty)
        Note(
          c.root
              ? t('none')
              : l(
                  'Kết nối root để xem tùy chọn sạc của máy.',
                  'Connect to view available charging controls.',
                ),
        )
      else
        Panel(children: charging),
    ];
  }

  String bracket(String s) =>
      RegExp(r'\[([^\]]+)\]').firstMatch(s)?.group(1) ?? s;

  String get uptime {
    final seconds = c.n('info.uptime');
    return c.has('info.uptime')
        ? '${seconds ~/ 3600}h ${seconds % 3600 ~/ 60}m'
        : '—';
  }

  List<Widget> system() {
    final recompress = Entry(
      l('Nén lại ZRAM khi ghi', 'ZRAM compression retries'),
      icon: LucideIcons.layers,
      hint: l('Giới hạn số thuật toán bổ sung', 'Limit additional compressors'),
      onTap: () => openExplorer(context, c, go, query: zramImmediate),
    );
    final volume = Entry(
      'F2FS',
      icon: LucideIcons.layers,
      hint: l(
        'Dọn rác, bộ đệm và I/O theo phân vùng',
        'Per-volume garbage collection, cache and I/O',
      ),
      onTap: () => openExplorer(context, c, go, query: f2fsRoot),
    );
    final mem = c.words(d('info.mem'));
    String ram(int index) => mem.length > index
        ? '${((int.tryParse(mem[index]) ?? 0) / 1024).toStringAsFixed(1)} GB'
        : '—';
    final metrics = Metrics([
      (l('RAM trống', 'Available RAM'), ram(1)),
      (l('Tổng RAM', 'Total RAM'), ram(0)),
      (t('uptime'), uptime),
    ]);
    if (!c.root) {
      return [
        metrics,
        Section(
          l('Công cụ kernel', 'Kernel tools'),
          icon: LucideIcons.slidersHorizontal,
        ),
        Panel(
          children: [
            Entry(
              'VM · ZRAM',
              icon: LucideIcons.memoryStick,
              hint: 'Swappiness, MGLRU',
              onTap: () => explain(context, c, 'zram'),
            ),
            Entry(
              "${t('storage')} · TCP",
              icon: LucideIcons.hardDrive,
              hint: "I/O, ${t('tcp')}",
              onTap: () => explain(context, c, 'io'),
            ),
            recompress,
            volume,
            Entry(
              'IRQ · SBalance',
              icon: LucideIcons.cpu,
              hint: t('sbD'),
              onTap: () => explain(context, c, 'irq'),
            ),
            Entry(
              t('oom'),
              icon: LucideIcons.shield,
              hint: t('oomApps'),
              onTap: () => explain(context, c, 'oomApps'),
            ),
          ],
        ),
      ];
    }
    final storage = [
      volume,
      if (c.has('io.sched'))
        select(
          'io',
          'io',
          'io.sched',
          '/sys/block/sd*/queue/scheduler',
          c.words(d('io.sched').replaceAll(RegExp(r'[\[\]]'), '')),
        ),
      if (c.has('io.ra'))
        select('ra', 'ra', 'io.ra', '/sys/block/sd*/queue/read_ahead_kb', [
          '128',
          '256',
          '512',
          '1024',
          '2048',
          '4096',
          '8192',
        ], unit: ' KiB'),
      if (c.has('tcp.cur'))
        select(
          'tcp',
          'tcp',
          'tcp.cur',
          '/proc/sys/net/ipv4/tcp_congestion_control',
          c.words(d('tcp.avail')),
        ),
    ];
    final mm = c.words(d('zram.mm')).map((s) => int.tryParse(s) ?? 0).toList();
    final vm = [
      recompress,
      if (c.has('vm.swappiness'))
        edit(
          t('swap'),
          'swap',
          'vm.swappiness',
          '/proc/sys/vm/swappiness',
          0,
          200,
        ),
      if (c.has('vm.vfs'))
        edit(
          t('vfs'),
          'vfs',
          'vm.vfs',
          '/proc/sys/vm/vfs_cache_pressure',
          0,
          1000,
        ),
      if (c.has('vm.dirty') || c.has('vm.bytes'))
        WritebackEntry(c, WritebackLimit(false, d('vm.dirty'), d('vm.bytes'))),
      if (c.has('vm.dirtybg') || c.has('vm.bgbytes'))
        WritebackEntry(
          c,
          WritebackLimit(true, d('vm.dirtybg'), d('vm.bgbytes')),
        ),
      if (c.has('mglru'))
        flag(
          'MGLRU',
          'mglru',
          'mglru',
          '/sys/kernel/mm/lru_gen/enabled',
          yes: 'y',
          no: 'n',
          hint: d('mglru'),
        ),
      if (c.has('zram.algo')) ...[
        Entry(
          'ZRAM',
          hint: c.show('zram.size', 1073741824, 1, ' GB'),
          value: bracket(d('zram.algo')),
          onHelp: () => explain(context, c, 'zram'),
        ),
        if (mm.length > 1 && mm[1] > 0)
          Entry(t('ratio'), value: '${(mm[0] / mm[1]).toStringAsFixed(2)}×'),
      ],
    ];

    final oom = [
      if (c.data.containsKey('oom.apps'))
        edit(
          t('oomApps'),
          'oomApps',
          'oom.apps',
          '/sys/module/oom_protect/parameters/apps',
          null,
          1022,
        ),
      if (c.data.containsKey('oom.unkill'))
        edit(
          t('oomUnkill'),
          'oomUnkill',
          'oom.unkill',
          '/sys/module/oom_protect/parameters/unkillable',
          null,
          254,
        ),
    ];
    final interrupts =
        c.data.entries
            .where((e) => RegExp(r'^irq\.\d+$').hasMatch(e.key))
            .map((e) => c.words(e.value))
            .where((fields) => fields.length == 3)
            .toList()
          ..sort(
            (a, b) =>
                (int.tryParse(b[0]) ?? 0).compareTo(int.tryParse(a[0]) ?? 0),
          );
    final affinities = {
      'auto': t('irqAuto'),
      for (var i = 0; i < c.n('irq.ncpu').clamp(1, 256); i++) '$i': 'CPU $i',
    };
    final irq = [
      if (c.has('sb.enabled'))
        flag(
          'SBalance',
          'sbalance',
          'sb.enabled',
          '/sys/module/sbalance/parameters/enabled',
          yes: 'Y',
          no: 'N',
          hint: t('sbD'),
        )
      else if (c.has('sb.running'))
        Entry('SBalance', value: t('on')),
      for (final fields in interrupts)
        choice(
          fields[2],
          'irq',
          affinities.containsKey(fields[1]) ? fields[1] : 'auto',
          affinities,
          (target) => c.send(['irq', fields[2], target]),
          hint: '${fields[0]} · CPU ${fields[1]}',
        ),
    ];
    return [
      metrics,
      if (storage.isNotEmpty) ...[
        Section(
          "${t('storage')} · ${t('network')}",
          icon: LucideIcons.hardDrive,
        ),
        Panel(children: storage),
      ],
      if (vm.isNotEmpty) ...[
        Section('VM · ZRAM', icon: LucideIcons.memoryStick),
        Panel(children: vm),
      ],
      if (oom.isNotEmpty) ...[
        Section(t('oom'), icon: LucideIcons.shield),
        Panel(children: oom),
      ],
      if (irq.isNotEmpty) ...[
        Section('IRQ', icon: LucideIcons.cpu),
        Panel(children: irq),
      ],
    ];
  }

  List<Widget> info() {
    final mem = c.words(d('info.mem'));
    return [
      Section(t('device'), icon: LucideIcons.smartphone),
      Panel(
        children: [
          for (final field in ['model', 'device', 'soc'])
            Entry(t(field), value: c.value('info.$field')),
          Entry(
            t('android'),
            value: "${c.value('info.android')} · API ${c.value('info.sdk')}",
          ),
          Entry(t('rom'), value: c.value('info.rom')),
          Entry(
            t('mem'),
            value: mem.length < 2 ? '—' : '${mem[1]} / ${mem[0]} MB',
          ),
          Entry(t('uptime'), value: uptime),
        ],
      ),
      Section(t('kernel'), icon: LucideIcons.circuitBoard),
      Panel(
        children: [
          Entry(t('kernel'), value: c.value('info.kernel')),
          if (c.root) ...[
            for (final field in ['ksu', 'susfs', 'selinux'])
              Entry(t(field), value: c.value('info.$field')),
            Entry(t('build'), hint: c.value('info.version')),
            Entry(
              l('Áp dụng khi khởi động', 'Boot module'),
              value: t(d('meta.boot') == '1' ? 'on' : 'off'),
            ),
          ],
        ],
      ),
      Section('DoraCore Toolkit', icon: LucideIcons.box),
      Panel(
        children: [
          Entry(
            l('Xuất module khởi động', 'Export boot module'),
            icon: LucideIcons.download,
            hint: l(
              'Lưu tệp ZIP cho Magisk hoặc KernelSU',
              'Save a ZIP for Magisk or KernelSU',
            ),
            onTap: c.busy ? null : c.exportBoot,
          ),
          Entry(
            l('Mã nguồn Toolkit', 'Toolkit source'),
            icon: LucideIcons.gitBranch,
            hint: 'dopaemon · v2.2',
            onTap: () => c.browse('source'),
          ),
          Entry(
            t('donate'),
            icon: LucideIcons.heart,
            hint: 'PayPal · dopaemon',
            onTap: () => c.browse('donate'),
          ),
        ],
      ),
      if (c.root)
        Panel(
          children: [
            Entry(
              t('reset'),
              icon: LucideIcons.rotateCcw,
              hint: t('resetD'),
              onTap: canWrite
                  ? () => ask(t('reset'), t('resetD'), ['reset'])
                  : null,
            ),
          ],
        ),
      Note(
        l(
          'Tắt SCX trước khi gỡ hoặc cập nhật ứng dụng.',
          'Stop SCX before uninstalling or updating.',
        ),
      ),
    ];
  }
}

Future<bool> _dialog(
  BuildContext context,
  Console c,
  String title,
  (Widget, bool) Function(StateSetter) content,
) async {
  return await showDialog<bool>(
        context: context,
        builder: (context) => StatefulBuilder(
          builder: (context, update) {
            final (body, valid) = content(update);
            return AlertDialog(
              scrollable: true,
              title: Text(title),
              content: body,
              actions: [
                TextButton(
                  onPressed: () => Navigator.pop(context, false),
                  child: Text(c.l('Hủy', 'Cancel')),
                ),
                FilledButton(
                  onPressed: valid ? () => Navigator.pop(context, true) : null,
                  child: Text(c.t('apply')),
                ),
              ],
            );
          },
        ),
      ) ??
      false;
}

Future<String?> _editor(
  BuildContext context,
  Console c,
  String title,
  String initial,
  int? min,
  int max,
) async {
  var raw = initial;
  final packages = RegExp(r'^[A-Za-z][A-Za-z0-9_]*(\.[A-Za-z][A-Za-z0-9_]*)+$');
  final accepted = await _dialog(context, c, title, (update) {
    final valid = min == null
        ? raw.length <= max &&
              (raw.isEmpty || raw.split(',').every(packages.hasMatch))
        : RegExp(r'^\d{1,6}$').hasMatch(raw) &&
              int.parse(raw) >= min &&
              int.parse(raw) <= max;
    return (
      TextFormField(
        initialValue: initial,
        autofocus: true,
        autocorrect: false,
        enableSuggestions: false,
        keyboardType: min == null ? TextInputType.text : TextInputType.number,
        maxLines: min == null ? 4 : 1,
        minLines: 1,
        decoration: InputDecoration(
          helperText: min == null ? c.t('oomHint') : '$min – $max',
          helperMaxLines: 2,
          errorText: valid
              ? null
              : min == null
              ? c.l('Danh sách tên gói không hợp lệ.', 'Invalid package list.')
              : c.l(
                  'Nhập số từ $min đến $max.',
                  'Enter a number from $min to $max.',
                ),
          errorMaxLines: 2,
        ),
        onChanged: (value) => update(
          () => raw = min == null
              ? value.replaceAll(RegExp(r'\s+'), '')
              : value.trim(),
        ),
      ),
      valid,
    );
  });
  if (!accepted) return null;
  return min == null ? raw : int.parse(raw).toString();
}
