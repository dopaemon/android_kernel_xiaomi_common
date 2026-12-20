// SPDX-License-Identifier: GPL-2.0-only
import 'dart:math' as math;
import 'package:flutter/material.dart';
import 'package:lucide_icons_flutter/lucide_icons.dart';
import 'console.dart';
import 'parts.dart';
import 'explorer.dart';
import 'game_settings.dart';

class Dashboard extends StatelessWidget {
  const Dashboard(this.c, this.go, {super.key});
  final Console c;
  final void Function(String) go;
  @override
  Widget build(BuildContext context) {
    final memory = c
        .words(c.d('info.mem'))
        .map((v) => int.tryParse(v) ?? 0)
        .toList();
    final used = memory.length < 2 || memory.first <= 0
        ? null
        : (1 - memory[1] / memory[0]).clamp(0.0, 1.0);
    final model = c.d('info.model');
    final device = model.startsWith('sdk_gphone')
        ? 'Android Emulator'
        : model.replaceAll('_', ' ');
    final peakCpu = c.data.entries
        .where((e) => e.key.startsWith('cpu.') && e.key.endsWith('.max'))
        .fold<int>(0, (v, e) => math.max(v, int.tryParse(e.value) ?? 0));
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        _Hero(c),
        if (c.error.isNotEmpty) ErrorLine(c),
        InkWell(
          key: const Key('device'),
          borderRadius: BorderRadius.circular(10),
          onTap: () => go('info'),
          child: Padding(
            padding: const EdgeInsets.fromLTRB(3, 12, 3, 8),
            child: Row(
              children: [
                Icon(LucideIcons.smartphone, size: 16, color: context.dim),
                const SizedBox(width: 7),
                Expanded(
                  child: Text(
                    [
                      if (device.isNotEmpty) device,
                      if (c.has('info.android'))
                        'Android ${c.d('info.android')}',
                    ].join('   ·   '),
                    maxLines: 1,
                    overflow: TextOverflow.ellipsis,
                    style: strong(
                      13,
                      color: context.dim,
                      weight: FontWeight.w600,
                    ),
                  ),
                ),
                const SizedBox(width: 6),
                Icon(LucideIcons.chevronRight, size: 16, color: context.dim),
              ],
            ),
          ),
        ),
        const SizedBox(height: 5),
        Material(
          color: context.paper,
          shape: RoundedRectangleBorder(
            borderRadius: BorderRadius.circular(17),
            side: BorderSide(color: context.line),
          ),
          clipBehavior: Clip.antiAlias,
          child: InkWell(
            key: const Key('explore'),
            onTap: () => openExplorer(context, c, go),
            child: Padding(
              padding: const EdgeInsets.all(14),
              child: Row(
                children: [
                  Container(
                    padding: const EdgeInsets.all(11),
                    decoration: BoxDecoration(
                      color: context.accent.withValues(alpha: .10),
                      borderRadius: BorderRadius.circular(13),
                    ),
                    child: Icon(
                      LucideIcons.folderSearch,
                      color: context.accent,
                      size: 23,
                    ),
                  ),
                  const SizedBox(width: 13),
                  Expanded(
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        Text(
                          c.l('Khám phá kernel', 'Kernel explorer'),
                          style: strong(17, weight: FontWeight.w700),
                        ),
                        const SizedBox(height: 3),
                        Text(
                          '/sys   ·   /proc/sys   ·   Kconfig',
                          style: strong(
                            12,
                            color: context.dim,
                            weight: FontWeight.w500,
                          ),
                        ),
                      ],
                    ),
                  ),
                  Icon(
                    LucideIcons.arrowUpRight,
                    size: 20,
                    color: context.accent,
                  ),
                ],
              ),
            ),
          ),
        ),
        Section(
          c.l('Theo dõi', 'Monitor'),
          trailing: Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              Container(
                width: 6,
                height: 6,
                decoration: BoxDecoration(
                  shape: BoxShape.circle,
                  color: context.accent,
                  boxShadow: [
                    BoxShadow(
                      color: context.accent.withValues(alpha: .5),
                      blurRadius: 7,
                    ),
                  ],
                ),
              ),
              const SizedBox(width: 6),
              Text('LIVE', style: speed(10, context.accent, spacing: 1.2)),
            ],
          ),
        ),
        Material(
          key: const Key('gauges'),
          color: context.paper,
          shape: RoundedRectangleBorder(
            side: BorderSide(color: context.line),
            borderRadius: BorderRadius.circular(18),
          ),
          child: Padding(
            padding: const EdgeInsets.symmetric(horizontal: 5, vertical: 12),
            child: Row(
              children: [
                _Gauge(
                  label: 'RAM',
                  value: used == null ? '—' : '${(used * 100).round()}',
                  unit: '%',
                  level: used ?? 0,
                  color: context.accent,
                  icon: LucideIcons.memoryStick,
                  onTap: () => go('system'),
                ),
                _Gauge(
                  label: c.t('battery'),
                  value: c.value('bat.cap'),
                  unit: '%',
                  level: c.n('bat.cap') / 100,
                  color: context.ice,
                  icon: LucideIcons.batteryCharging,
                  onTap: () => go('battery'),
                ),
                _Gauge(
                  label: c.l('Nhiệt độ pin', 'Battery temp'),
                  value: c.show('bat.temp', 10, 1, ''),
                  unit: '°C',
                  level: c.n('bat.temp') / 600,
                  color: context.heat,
                  icon: LucideIcons.thermometer,
                  onTap: () => go('battery'),
                ),
              ],
            ),
          ),
        ),
        Section(c.l('Điều khiển nhanh', 'Quick controls')),
        GameShortcut(
          vi: c.vi,
          onTap: () => openExplorer(context, c, go, group: 'game'),
        ),
        const SizedBox(height: 10),
        _Tile(
          label: c.l('Bộ lập lịch', 'Scheduler'),
          icon: LucideIcons.activity,
          hint: c.root ? c.scxName : 'BORE   /   SCX',
          color: context.accent,
          onTap: () => go('scx'),
          featured: true,
        ),
        const SizedBox(height: 10),
        Row(
          children: [
            Expanded(
              child: _Tile(
                label: 'CPU',
                icon: LucideIcons.cpu,
                color: context.ice,
                onTap: () => go('cpu'),
                hint: peakCpu > 0
                    ? 'Max ${(peakCpu / 1e6).toStringAsFixed(2)} GHz'
                    : c.value('irq.ncpu', c.l(' nhân', ' cores')),
              ),
            ),
            const SizedBox(width: 10),
            Expanded(
              child: _Tile(
                label: 'GPU',
                icon: LucideIcons.layers3,
                color: context.heat,
                onTap: () => go('gpu'),
                hint: c.has('gpu.max')
                    ? 'Max ${c.value('gpu.max', ' MHz')}'
                    : c.l('Đồ họa', 'Graphics'),
              ),
            ),
          ],
        ),
        const SizedBox(height: 10),
        Panel(
          children: [
            Entry(
              c.t('display'),
              icon: LucideIcons.monitor,
              value: c.value('display.current', ' Hz'),
              onTap: () => go('display'),
            ),
            Entry(
              c.t('info'),
              icon: LucideIcons.info,
              hint: c.d('info.kernel'),
              onTap: () => go('info'),
            ),
          ],
        ),
        if (c.root) ...savedSettings(context, c),
      ],
    );
  }
}

List<Widget> savedSettings(BuildContext context, Console c) {
  final hint = c.d('meta.boot') == '1'
      ? c.l(
          'Module Toolkit khôi phục cấu hình khi khởi động.',
          'Toolkit restores your settings on boot.',
        )
      : c.l(
          'Áp dụng thủ công sau khi khởi động hoặc xuất module trong Thông tin thiết bị.',
          'Reapply after reboot or export the module from Device info.',
        );
  return [
    Section(c.l('Cấu hình đã lưu', 'Saved settings')),
    Panel(
      children: [
        Entry(
          c.l('Kiểm tra cấu hình', 'Check settings'),
          icon: LucideIcons.listChecks,
          onTap: c.busy ? null : () => c.send(['check']),
        ),
        Entry(
          c.l('Áp dụng lại', 'Reapply'),
          icon: LucideIcons.rotateCcw,
          hint: hint,
          onTap: c.busy
              ? null
              : () async {
                  if (await confirm(
                    context,
                    c,
                    c.l('Áp dụng lại cấu hình?', 'Reapply settings?'),
                    hint,
                  )) {
                    await c.send(['apply']);
                  }
                },
        ),
      ],
    ),
  ];
}

class _Hero extends StatelessWidget {
  const _Hero(this.c);
  final Console c;
  @override
  Widget build(BuildContext context) => LayoutBuilder(
    builder: (ctx, box) {
      final width = box.maxWidth;
      final scale = (width / 374).clamp(.8, 1.25);
      return Container(
        key: const Key('hero'),
        height: 202 * scale,
        clipBehavior: Clip.antiAlias,
        decoration: BoxDecoration(
          borderRadius: BorderRadius.circular(20),
          color: Colors.black,
          border: Border.all(color: const Color(0xff394032)),
          boxShadow: const [
            BoxShadow(
              blurRadius: 18,
              offset: Offset(0, 4),
              color: Color(0x1e000000),
            ),
          ],
        ),
        child: Stack(
          fit: StackFit.expand,
          children: [
            TweenAnimationBuilder<double>(
              tween: Tween(begin: 1.08, end: 1),
              duration: const Duration(milliseconds: 950),
              curve: Curves.easeOutCubic,
              builder: (_, v, child) => Transform.scale(scale: v, child: child),
              child: Image.asset(
                'assets/drake.webp',
                fit: BoxFit.cover,
                alignment: const Alignment(-.64, 0),
                excludeFromSemantics: true,
              ),
            ),
            const DecoratedBox(
              decoration: BoxDecoration(
                gradient: LinearGradient(
                  colors: [
                    Color(0xb80c0f10),
                    Color(0xa1080a0c),
                    Colors.transparent,
                  ],
                  stops: [0, .28, .64],
                ),
              ),
            ),
            const DecoratedBox(
              decoration: BoxDecoration(
                gradient: LinearGradient(
                  begin: Alignment.bottomCenter,
                  end: Alignment.topCenter,
                  colors: [Color(0xc9000000), Colors.transparent],
                  stops: [0, .32],
                ),
              ),
            ),
            Positioned(
              left: 18 * scale,
              top: 16 * scale,
              bottom: 14 * scale,
              right: width * .38,
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  FittedBox(
                    fit: BoxFit.scaleDown,
                    child: Text(
                      'TOOLKIT   /   V4.0',
                      style: speed(
                        10 * scale,
                        const Color(0xffc9cdd1),
                        spacing: 1.65,
                      ),
                    ),
                  ),
                  const Spacer(),
                  FittedBox(
                    fit: BoxFit.scaleDown,
                    alignment: Alignment.centerLeft,
                    child: Padding(
                      padding: const EdgeInsets.only(right: 5),
                      child: Column(
                        crossAxisAlignment: CrossAxisAlignment.start,
                        children: [
                          Text(
                            'DORA',
                            textScaler: TextScaler.noScaling,
                            style: speed(
                              38 * scale,
                              Colors.white,
                              italic: true,
                              height: 1,
                              spacing: -1.45,
                            ),
                          ),
                          Text(
                            'CORE',
                            textScaler: TextScaler.noScaling,
                            style: speed(
                              38 * scale,
                              lime,
                              italic: true,
                              height: .99,
                              spacing: -1.45,
                            ),
                          ),
                        ],
                      ),
                    ),
                  ),
                  const Spacer(),
                  RootButton(c, compact: true),
                ],
              ),
            ),
            Positioned(
              bottom: 9,
              right: 14,
              child: Slashes(color: lime, size: 10 * scale),
            ),
          ],
        ),
      );
    },
  );
}

class RootButton extends StatelessWidget {
  const RootButton(this.c, {super.key, this.compact = false});
  final Console c;
  final bool compact;
  @override
  Widget build(BuildContext context) {
    final title = c.root
        ? c.l('Đã kết nối', 'Connected')
        : c.busy
        ? c.l('Đang kết nối', 'Connecting')
        : c.l('Kết nối root', 'Connect root');
    final button = Material(
      color: compact ? lime : context.accent.withValues(alpha: .1),
      shape: BeveledRectangleBorder(
        borderRadius: const BorderRadius.only(
          topLeft: Radius.circular(9),
          bottomRight: Radius.circular(9),
        ),
        side: compact
            ? BorderSide.none
            : BorderSide(color: context.accent.withValues(alpha: .4)),
      ),
      clipBehavior: Clip.antiAlias,
      child: InkWell(
        key: const Key('root'),
        onTap: c.busy
            ? null
            : c.root
            ? () => c.refresh()
            : () => c.refresh(connect: true),
        child: Container(
          padding: const EdgeInsets.symmetric(horizontal: 14),
          constraints: const BoxConstraints(minHeight: 46),
          alignment: compact ? null : Alignment.center,
          child: FittedBox(
            fit: BoxFit.scaleDown,
            child: Row(
              mainAxisSize: MainAxisSize.min,
              children: [
                Icon(
                  c.root ? LucideIcons.shieldCheck : LucideIcons.keyRound,
                  color: compact ? black : context.accent,
                  size: 17,
                ),
                const SizedBox(width: 9),
                Text(
                  title,
                  style: strong(
                    15,
                    color: compact ? black : context.accent,
                    weight: FontWeight.w800,
                  ),
                ),
                const SizedBox(width: 10),
                Icon(
                  c.root ? LucideIcons.refreshCw : LucideIcons.chevronsRight,
                  size: 17,
                  color: compact ? black : context.accent,
                ),
              ],
            ),
          ),
        ),
      ),
    );
    return compact
        ? Align(alignment: Alignment.centerLeft, child: button)
        : button;
  }
}

class ErrorLine extends StatelessWidget {
  const ErrorLine(this.c, {super.key});
  final Console c;
  @override
  Widget build(BuildContext context) => InkWell(
    onTap: () => messageBox(context, c.error, c.details),
    child: Padding(
      padding: const EdgeInsets.all(9),
      child: Text(c.error, style: strong(13, color: context.heat)),
    ),
  );
}

class _Gauge extends StatelessWidget {
  const _Gauge({
    required this.label,
    required this.value,
    required this.unit,
    required this.level,
    required this.color,
    required this.icon,
    required this.onTap,
  });
  final String label, value, unit;
  final double level;
  final Color color;
  final IconData icon;
  final VoidCallback onTap;
  @override
  Widget build(BuildContext context) => Expanded(
    child: InkWell(
      onTap: onTap,
      borderRadius: BorderRadius.circular(12),
      child: LayoutBuilder(
        builder: (context, box) {
          final size = math.min(126.0, box.maxWidth * .9);
          return Column(
            children: [
              SizedBox(
                width: size,
                height: size * .86,
                child: Stack(
                  alignment: Alignment.center,
                  children: [
                    Positioned.fill(
                      child: TweenAnimationBuilder<double>(
                        tween: Tween(begin: 0, end: level.clamp(0, 1)),
                        duration: const Duration(milliseconds: 700),
                        curve: Curves.easeOutQuart,
                        builder: (_, v, _) =>
                            CustomPaint(painter: _Dial(v, color, context.line)),
                      ),
                    ),
                    Positioned(
                      top: size * .215,
                      child: Icon(icon, color: color, size: size * .18),
                    ),
                    Positioned(
                      top: size * .42,
                      left: size * .172,
                      right: size * .172,
                      child: FittedBox(
                        fit: BoxFit.scaleDown,
                        child: Text.rich(
                          TextSpan(
                            text: value,
                            style: speed(
                              size * .221,
                              context.text,
                              spacing: -.85,
                              height: 1.15,
                            ),
                            children: [
                              if (value != '—')
                                TextSpan(
                                  text: unit,
                                  style: speed(size * .115, color),
                                ),
                            ],
                          ),
                        ),
                      ),
                    ),
                  ],
                ),
              ),
              Padding(
                padding: const EdgeInsets.symmetric(horizontal: 3),
                child: FittedBox(
                  fit: BoxFit.scaleDown,
                  child: Text(
                    label,
                    style: strong(
                      13,
                      color: context.dim,
                      weight: FontWeight.w600,
                    ),
                  ),
                ),
              ),
            ],
          );
        },
      ),
    ),
  );
}

class _Dial extends CustomPainter {
  const _Dial(this.v, this.color, this.track);
  final double v;
  final Color color, track;
  @override
  void paint(Canvas c, Size size) {
    const start = math.pi * .78, sweep = math.pi * 1.44;
    final radius = size.width * .455;
    c.translate(size.width / 2, size.width * .5);
    final brush = Paint()
      ..style = PaintingStyle.stroke
      ..strokeCap = StrokeCap.round;
    final rect = Rect.fromCircle(center: Offset.zero, radius: radius);
    brush
      ..strokeWidth = size.width * .051
      ..color = track;
    c.drawArc(rect, start, sweep, false, brush);
    if (v > 0) {
      brush
        ..color = color.withValues(alpha: .35)
        ..maskFilter = const MaskFilter.blur(BlurStyle.normal, 4);
      c.drawArc(rect, start, sweep * v, false, brush);
      brush
        ..maskFilter = null
        ..color = color
        ..shader = SweepGradient(
          startAngle: 0,
          endAngle: sweep,
          transform: const GradientRotation(start),
          colors: [color.withValues(alpha: .57), color],
        ).createShader(rect);
      c.drawArc(rect, start, sweep * v, false, brush);
      brush.shader = null;
    }
    brush
      ..strokeCap = StrokeCap.butt
      ..strokeWidth = 1.35;
    for (int i = 0; i <= 34; i++) {
      final dir = Offset.fromDirection(start + sweep * i / 34);
      brush.color = i / 34 <= v ? color.withValues(alpha: .74) : track;
      c.drawLine(
        dir * (radius * .858),
        dir * (radius * (i.isEven ? 0.765 : .805)),
        brush,
      );
    }
  }

  @override
  bool shouldRepaint(_Dial old) =>
      v != old.v || color != old.color || track != old.track;
}

class _Tile extends StatelessWidget {
  const _Tile({
    required this.label,
    required this.hint,
    required this.icon,
    required this.onTap,
    required this.color,
    this.featured = false,
  });
  final String label, hint;
  final IconData icon;
  final VoidCallback onTap;
  final Color color;
  final bool featured;
  @override
  Widget build(BuildContext context) {
    final tint = featured ? color.withValues(alpha: .36) : context.line;
    return Material(
      clipBehavior: Clip.antiAlias,
      color: context.paper,
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(16),
        side: BorderSide(color: tint),
      ),
      child: Ink(
        decoration: BoxDecoration(
          gradient: LinearGradient(
            colors: [
              color.withValues(alpha: featured ? 0.12 : .075),
              Colors.transparent,
            ],
            end: Alignment.bottomRight,
          ),
        ),
        child: InkWell(
          onTap: onTap,
          key: featured ? const Key('scheduler-tile') : null,
          child: Padding(
            padding: EdgeInsets.all(featured ? 16 : 14),
            child: Row(
              children: [
                Icon(icon, size: featured ? 28 : 23, color: color),
                SizedBox(width: featured ? 14 : 10),
                Expanded(
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.start,
                    children: [
                      Text(label, style: strong(featured ? 17 : 16)),
                      const SizedBox(height: 4),
                      Text(
                        hint,
                        style: strong(
                          12,
                          color: featured ? color : context.dim,
                          weight: FontWeight.w600,
                          spacing: featured ? 0.5 : 0,
                        ),
                      ),
                    ],
                  ),
                ),
                if (featured) ...[
                  Slashes(color: color.withValues(alpha: .35), size: 22),
                  const SizedBox(width: 12),
                ],
                Icon(
                  LucideIcons.chevronRight,
                  size: 17,
                  color: featured ? color : context.dim,
                ),
              ],
            ),
          ),
        ),
      ),
    );
  }
}

class Scheduler extends StatefulWidget {
  const Scheduler(this.c, {super.key});
  final Console c;
  @override
  State<Scheduler> createState() => _SchedulerState();
}

class _SchedulerState extends State<Scheduler> {
  String? selected;
  @override
  Widget build(BuildContext context) {
    final c = widget.c;
    final state = c.scx['DC_STATE'];
    final foreign = state == 'foreign';
    final names = {
      'off': c.scx['DC_BORE'] == '0' ? c.l('Mặc định', 'Default') : 'BORE',
      'vtime': 'SCX · Vtime',
      'fifo': 'SCX · FIFO',
      'partial': 'SCX · Partial',
    };
    final hints = {
      'off': c.l(
        'Dừng SCX và dùng bộ lập lịch mặc định.',
        'Stop SCX and use the default scheduler.',
      ),
      'vtime': c.l(
        'Chia thời gian CPU theo trọng số.',
        'Share CPU time by weight.',
      ),
      'fifo': c.l(
        'Xử lý tác vụ theo thứ tự vào hàng đợi.',
        'Run tasks in order of arrival.',
      ),
      'partial': c.l(
        'Chỉ lập lịch cho tác vụ SCHED_EXT.',
        'Only schedule SCHED_EXT tasks.',
      ),
    };
    final mode = selected ?? (names.containsKey(state) ? state! : 'off');
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Panel(
          children: [
            Entry(
              c.l('Đang sử dụng', 'Active scheduler'),
              value: c.scxName,
              icon: LucideIcons.activity,
            ),
            if (c.root)
              Entry(
                c.l('Số lần bật SCX', 'SCX activations'),
                value: c.scx['DC_SEQ'] ?? '—',
              ),
          ],
        ),
        if (foreign)
          Note(
            c.l(
              'SCX đang do ứng dụng khác quản lý. Hãy dừng bằng ứng dụng đó.',
              'Use the other app that started SCX to stop it first.',
            ),
          ),
        if (c.scx.containsKey('failure'))
          Note(
            c.l(
              'Không đọc được trạng thái SCX. Kiểm tra BTF và kernel.',
              'SCX status unavailable. Check kernel and BTF support.',
            ),
          ),
        Section(c.l('Chọn chế độ', 'Select mode')),
        for (final (i, key) in names.keys.indexed)
          Padding(
            padding: const EdgeInsets.only(bottom: 10),
            child: Material(
              color: mode == key
                  ? Color.alphaBlend(
                      context.accent.withValues(alpha: .11),
                      context.paper,
                    )
                  : context.paper,
              shape: RoundedRectangleBorder(
                side: BorderSide(
                  color: mode == key ? context.accent : context.line,
                ),
                borderRadius: BorderRadius.circular(15),
              ),
              clipBehavior: Clip.antiAlias,
              child: Semantics(
                selected: mode == key,
                button: true,
                child: InkWell(
                  key: Key('mode-$key'),
                  onTap: foreign || c.busy
                      ? null
                      : () => setState(() => selected = key),
                  child: Padding(
                    padding: const EdgeInsets.symmetric(
                      vertical: 15,
                      horizontal: 15,
                    ),
                    child: Row(
                      children: [
                        Text(
                          '0${i + 1}',
                          style: speed(
                            16,
                            mode == key ? context.accent : context.dim,
                            italic: true,
                          ),
                        ),
                        const SizedBox(width: 16),
                        Expanded(
                          child: Column(
                            crossAxisAlignment: CrossAxisAlignment.start,
                            children: [
                              Text(
                                names[key]!,
                                style: strong(
                                  17,
                                  color: mode == key
                                      ? context.accent
                                      : context.text,
                                ),
                              ),
                              const SizedBox(height: 4),
                              Text(
                                hints[key]!,
                                style: TextStyle(
                                  color: context.dim,
                                  fontSize: 13,
                                ),
                              ),
                            ],
                          ),
                        ),
                        const SizedBox(width: 10),
                        Icon(
                          mode == key
                              ? LucideIcons.circleCheck
                              : LucideIcons.circle,
                          color: mode == key ? context.accent : context.line,
                          size: 21,
                        ),
                      ],
                    ),
                  ),
                ),
              ),
            ),
          ),
        Note(
          mode == 'fifo'
              ? c.l(
                  'FIFO có thể làm chậm thao tác khi CPU quá tải.',
                  'FIFO may affect responsiveness under heavy load.',
                )
              : c.l(
                  'SCX tắt sau khi khởi động lại. Hãy dừng SCX trước khi gỡ hoặc cập nhật ứng dụng.',
                  'SCX stops on reboot. Stop it before uninstalling or updating.',
                ),
        ),
        if (c.root)
          FilledButton.icon(
            style: FilledButton.styleFrom(minimumSize: const Size(0, 54)),
            onPressed:
                !names.containsKey(state) || c.busy || foreign || mode == state
                ? null
                : () => c.send(
                    mode == 'off' ? ['stop', 'vtime'] : ['start', mode],
                    scheduler: true,
                  ),
            icon: const Icon(LucideIcons.power),
            label: Text(
              mode == state
                  ? c.t('active')
                  : mode == 'off'
                  ? c.l('Tắt SCX', 'Stop SCX')
                  : '${c.t("apply")} · ${names[mode]}',
              style: strong(16),
            ),
          ),
      ],
    );
  }
}
