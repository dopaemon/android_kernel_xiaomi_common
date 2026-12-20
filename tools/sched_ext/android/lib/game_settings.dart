// SPDX-License-Identifier: GPL-2.0-only
import 'package:flutter/material.dart';

import 'kernel_index.dart';
import 'parts.dart';

const frameTrackingPath = '/proc/game_opt/frame_load_track/flt_enable';
const selfAffinityPath = '/proc/game_opt/skip_gameself_setaffinity';
const frameWindowPath = '/proc/game_opt/frame_load_track/std_window_size';

String? gameHelp(String path, bool vi) {
  String l(String vn, String en) => vi ? vn : en;
  if (path.endsWith('/target_fps') && path.startsWith('/proc/game_opt/')) {
    return l(
      'Mốc FPS dùng để tính thời gian xử lý khung hình. Tần số màn hình và giới hạn FPS của game vẫn giữ nguyên.',
      'The kernel uses this target for frame timing. Display refresh rate and the game’s FPS limit stay unchanged.',
    );
  }
  return switch (path) {
    inputBoostPath => l(
      'Mỗi cụm dùng mức của CPU đại diện. Tám mức 0 tắt cả tăng xung và tăng tốc lập lịch khi chạm. Xung cao có thể làm tăng nhiệt và hao pin.',
      'Each policy uses its representative CPU. Eight zeros disable both touch frequency and scheduler boosts. Higher clocks can increase heat and battery use.',
    ),
    frameTrackingPath => l(
      'Mỗi lần ghi xóa bộ đếm và danh sách tác vụ đang theo dõi. Lần ghi đầu đăng ký theo dõi đến khi khởi động lại. Cần game và luồng dựng hình do hệ thống nhận diện.',
      'Each write clears counters and tracked tasks. The first write registers hooks until reboot. Tracking requires the system to identify the game and render threads.',
    ),
    selfAffinityPath => l(
      'Bật để bỏ qua yêu cầu tự ghim CPU của tiến trình game mà hệ thống đã chọn. Kernel đã xử lý riêng một số game Unity.',
      'When enabled, the selected game’s own CPU affinity requests are ignored. The kernel already handles some Unity games separately.',
    ),
    frameWindowPath => l(
      'Cửa sổ chuẩn hóa tải. Đây là đơn vị đo của bộ theo dõi khung hình.',
      'The tracking window normalizes measured frame load.',
    ),
    '/proc/game_opt/task_boost/htb_enable' => l(
      'Tắt sẽ xóa danh sách tác vụ nặng mà driver đã nhận diện.',
      'Disabling clears the heavy tasks identified by the driver.',
    ),
    '/proc/game_opt/task_boost/htb_strategy' => l(
      'Chọn mốc dùng để tính thời gian chạy của tác vụ nặng.',
      'Choose the reference for heavy task runtime.',
    ),
    _ => null,
  };
}

String gameValue(String path, String raw, bool vi) {
  if (path.endsWith('/target_fps')) return '$raw FPS';
  if (path == frameWindowPath) {
    return '${(int.parse(raw) / 1000000).toStringAsFixed(2)} ms · $raw';
  }
  if (path == '/proc/game_opt/task_boost/htb_strategy') {
    return raw == '0'
        ? (vi ? 'Khi tác vụ thức' : 'Task wakeup')
        : (vi ? 'Theo khung hình' : 'Frame timing');
  }
  if (raw == '0') return vi ? 'Tắt' : 'Off';
  if (raw == '1') return vi ? 'Bật' : 'On';
  return raw;
}

class GameShortcut extends StatelessWidget {
  const GameShortcut({super.key, required this.vi, required this.onTap});
  final bool vi;
  final VoidCallback onTap;

  @override
  Widget build(BuildContext context) => Material(
    clipBehavior: Clip.antiAlias,
    color: context.paper,
    shape: RoundedRectangleBorder(
      side: BorderSide(color: context.ice.withValues(alpha: .4)),
      borderRadius: BorderRadius.circular(17),
    ),
    child: Ink(
      decoration: BoxDecoration(
        gradient: LinearGradient(
          colors: [context.ice.withValues(alpha: .15), Colors.transparent],
        ),
      ),
      child: InkWell(
        key: const Key('game-shortcut'),
        onTap: onTap,
        child: Padding(
          padding: const EdgeInsets.all(15),
          child: Row(
            children: [
              Icon(Icons.sports_esports_outlined, size: 32, color: context.ice),
              const SizedBox(width: 14),
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(vi ? 'Trò chơi' : 'Gaming', style: strong(18)),
                    Text(
                      vi
                          ? 'Khung hình, cảm ứng và CPU'
                          : 'Frame timing, touch and CPU',
                      style: strong(
                        13,
                        color: context.dim,
                        weight: FontWeight.w500,
                      ),
                    ),
                  ],
                ),
              ),
              Slashes(color: context.ice, size: 19),
              const SizedBox(width: 12),
              Icon(Icons.arrow_outward, size: 19, color: context.ice),
            ],
          ),
        ),
      ),
    ),
  );
}

class GameControls extends StatelessWidget {
  const GameControls({
    super.key,
    required this.rows,
    required this.vi,
    required this.live,
    required this.loading,
    required this.description,
    required this.connectionError,
    required this.onConnect,
    required this.onSelect,
  });
  final List<EntryData> rows;
  final bool vi, live, loading;
  final String description, connectionError;
  final VoidCallback? onConnect;
  final ValueChanged<EntryData> onSelect;

  int category(String p) {
    if (p.startsWith('/proc/sys/net/')) return 2;
    if (p.contains('/early_detect/') || p.contains('/frame_load_track/')) {
      return 0;
    }
    return 1;
  }

  @override
  Widget build(BuildContext context) {
    String l(String vn, String en) => vi ? vn : en;
    final titles = [
      l('Khung hình', 'Frame timing'),
      l('Tác vụ và cảm ứng', 'Tasks and touch'),
      l('Kết nối', 'Connectivity'),
    ];
    final icons = [Icons.speed, Icons.touch_app_outlined, Icons.wifi];
    final groups = List.generate(
      titles.length,
      (i) => rows.where((row) => category(row.name) == i).toList(),
    );
    return ListView(
      padding: const EdgeInsets.fromLTRB(16, 4, 16, 28),
      children: [
        _FrameBudget(vi: vi),
        const SizedBox(height: 12),
        if (loading)
          const LinearProgressIndicator()
        else ...[
          Note(description),
          if (!live && connectionError.isNotEmpty)
            Padding(
              padding: const EdgeInsets.only(bottom: 10),
              child: Semantics(
                liveRegion: true,
                child: Text(
                  connectionError,
                  style: TextStyle(color: context.heat),
                ),
              ),
            ),
          if (!live)
            FilledButton.icon(
              key: const Key('game-connect'),
              onPressed: onConnect,
              icon: const Icon(Icons.key),
              label: Text(l('Kết nối root', 'Connect root')),
            ),
          if (live && rows.isEmpty)
            Note(
              l(
                'Không tìm thấy điều khiển trò chơi trên thiết bị này.',
                'No gaming controls found on this device.',
              ),
            ),
          for (final (i, items) in groups.indexed)
            if (items.isNotEmpty) ...[
              Section(
                titles[i],
                icon: icons[i],
                trailing: Text(
                  '${items.length}',
                  style: strong(13, color: context.dim),
                ),
              ),
              Panel(
                children: [
                  for (final row in items)
                    Entry(
                      row.rule!
                          .name(vi)
                          .replaceFirst('Oplus · ', '')
                          .replaceFirst('Oplus ', ''),
                      key: ValueKey('game-${row.name}'),
                      hint: row.name.split('/').last,
                      icon: live && row.hasEditor
                          ? Icons.tune
                          : Icons.info_outline,
                      onTap: () => onSelect(row),
                    ),
                ],
              ),
            ],
        ],
      ],
    );
  }
}

class _FrameBudget extends StatefulWidget {
  const _FrameBudget({required this.vi});
  final bool vi;
  @override
  State<_FrameBudget> createState() => _FrameBudgetState();
}

class _FrameBudgetState extends State<_FrameBudget>
    with AutomaticKeepAliveClientMixin {
  @override
  bool get wantKeepAlive => true;
  int fps = 120;
  @override
  Widget build(BuildContext context) {
    super.build(context);
    final vi = widget.vi;
    return Container(
      padding: const EdgeInsets.all(18),
      decoration: BoxDecoration(
        borderRadius: BorderRadius.circular(20),
        border: Border.all(color: context.ice.withValues(alpha: .45)),
        gradient: LinearGradient(
          colors: [context.ice.withValues(alpha: .14), context.paper],
          end: Alignment.bottomRight,
        ),
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            children: [
              Icon(Icons.timer_outlined, color: context.ice, size: 20),
              const SizedBox(width: 8),
              Expanded(
                child: Text(
                  vi ? 'Thời gian mỗi khung hình' : 'Time per frame',
                  style: strong(15),
                ),
              ),
              Slashes(color: context.ice),
            ],
          ),
          const SizedBox(height: 10),
          Text(
            '${(1000 / fps).toStringAsFixed(2)} ms',
            style: speed(32, context.ice),
          ),
          const SizedBox(height: 8),
          Wrap(
            spacing: 6,
            children: [
              for (final rate in [60, 90, 120, 144])
                ChoiceChip(
                  key: Key('budget-$rate'),
                  label: Text(
                    '$rate FPS',
                    style: strong(
                      12,
                      color: fps == rate
                          ? context.scheme.onPrimary
                          : context.text,
                    ),
                  ),
                  showCheckmark: false,
                  selectedColor: context.accent,
                  selected: fps == rate,
                  onSelected: (_) => setState(() => fps = rate),
                ),
            ],
          ),
          const SizedBox(height: 6),
          Text(
            vi
                ? 'Bảng tính tham khảo. Chọn FPS ở đây không đổi thiết lập.'
                : 'Calculator only. Selecting an FPS here leaves settings unchanged.',
            style: TextStyle(color: context.dim, fontSize: 13),
          ),
        ],
      ),
    );
  }
}

class TouchBoostFields extends StatelessWidget {
  const TouchBoostFields({
    super.key,
    required this.vi,
    required this.policies,
    required this.value,
    required this.onChanged,
  });
  final bool vi;
  final List<BoostPolicy> policies;
  final String value;
  final ValueChanged<String> onChanged;

  @override
  Widget build(BuildContext context) {
    final values = value.split(' ');
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Note(
          vi
              ? 'Chọn một mức cho tất cả CPU cùng cụm. Mức 0 không yêu cầu tăng xung.'
              : 'Choose a level for all CPUs sharing a policy. Zero requests no frequency boost.',
        ),
        for (final p in policies)
          Builder(
            builder: (context) {
              final current = {for (final cpu in p.cpus) values[cpu]};
              final label = 'CPU ${p.cpus.join(", ")}';
              final selected = current.length == 1 ? current.single : '';
              return Panel(
                children: [
                  Entry(
                    label,
                    key: Key('boost-${p.cpus.first}'),
                    icon: Icons.memory,
                    hint: selected.isEmpty
                        ? (vi ? 'Nhiều mức' : 'Mixed levels')
                        : selected == '0'
                        ? (vi ? 'Tắt' : 'Off')
                        : '$selected kHz',
                    onTap: () async {
                      final result = await pick(context, label, {
                        '0': vi ? 'Tắt' : 'Off',
                        for (final level in p.frequencies) level: '$level kHz',
                      }, selected);
                      if (!context.mounted || result == null) return;
                      final updated = List<String>.of(values);
                      for (final cpu in p.cpus) {
                        updated[cpu] = result;
                      }
                      onChanged(updated.join(' '));
                    },
                  ),
                ],
              );
            },
          ),
      ],
    );
  }
}
