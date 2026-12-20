// SPDX-License-Identifier: GPL-2.0-only
import 'package:flutter/material.dart';
import 'package:lucide_icons_flutter/lucide_icons.dart';

import 'console.dart';
import 'parts.dart';

const zramImmediate = '/proc/sys/vm/zram_recomp_immediate';
const _mib = 1024 * 1024;

String zramHint(bool vi) => vi
    ? 'Mức 0 chỉ thử thuật toán chính. Mức 1–3 cho phép thử thêm thuật toán đã cấu hình nếu trang vẫn quá lớn. Áp dụng cho các lần ghi mới trên mọi ổ ZRAM. Thử nhiều hơn có thể tăng tải CPU.'
    : 'Level 0 tries only the primary compressor. Levels 1–3 allow extra configured compressors if a page is still too large. This affects future writes across all ZRAM devices. Extra attempts may use more CPU.';

String zramValue(String value, bool vi) => value == '0'
    ? (vi ? 'Chỉ thuật toán chính' : 'Primary only')
    : (vi ? 'Tối đa +$value' : 'Up to +$value');

/// The kernel clears the other representation on a successful mode switch.
/// Keep both observed numbers unchanged until the user confirms the pair.
class WritebackLimit {
  const WritebackLimit(this.background, this.ratio, this.bytes);
  final bool background;
  final String ratio, bytes;
  String get prefix => '/proc/sys/vm/dirty_${background ? 'background_' : ''}';
  String path(bool absolute) => '$prefix${absolute ? 'bytes' : 'ratio'}';
  bool get absolute => bytes != '0';
  bool get supported =>
      (ratio == '0' || valid(ratio, false)) &&
      (bytes == '0' || valid(bytes, true)) &&
      (ratio == '0' || bytes == '0');

  static bool valid(String text, bool absolute) {
    if (!RegExp(r'^[1-9][0-9]{0,8}$').hasMatch(text)) return false;
    final n = int.parse(text);
    return absolute ? n >= _mib && n <= 512 * _mib : n <= 100;
  }

  String get current => absolute ? bytes : ratio;
  String get display {
    final value = int.tryParse(bytes);
    if (!absolute) return '$ratio%';
    if (value != null && value % _mib == 0) return '${value ~/ _mib} MiB';
    return '$bytes B';
  }

  String title(bool vi) => background
      ? (vi ? 'Bắt đầu ghi nền' : 'Start background writeback')
      : (vi ? 'Giới hạn trang chờ ghi' : 'Dirty page limit');
}

class WritebackEntry extends StatelessWidget {
  const WritebackEntry(this.console, this.limit, {super.key});
  final Console console;
  final WritebackLimit limit;

  @override
  Widget build(BuildContext context) {
    final c = console;
    return Entry(
      limit.title(c.vi),
      icon: limit.background ? LucideIcons.timer : LucideIcons.gauge,
      value: limit.supported ? limit.display : '—',
      hint: !limit.supported
          ? c.l(
              'Chỉ xem · Cần đủ hai giá trị trong phạm vi hỗ trợ.',
              'View only · Both values must be available and supported.',
            )
          : limit.background
          ? c.l(
              'Ngưỡng để kernel bắt đầu ghi dữ liệu nền.',
              'When the kernel starts flushing in the background.',
            )
          : c.l(
              'Vượt ngưỡng có thể làm chậm tiến trình ghi.',
              'Writers may slow down above this threshold.',
            ),
      onTap: !limit.supported || !c.root || c.busy
          ? null
          : () async {
              final args = await showModalBottomSheet<List<String>>(
                context: context,
                showDragHandle: true,
                isScrollControlled: true,
                useSafeArea: true,
                builder: (_) => _WritebackSheet(c, limit),
              );
              if (context.mounted && args != null && c.root && !c.busy) {
                await c.send(args);
              }
            },
    );
  }
}

class _WritebackSheet extends StatefulWidget {
  const _WritebackSheet(this.console, this.limit);
  final Console console;
  final WritebackLimit limit;
  @override
  State<_WritebackSheet> createState() => _WritebackState();
}

class _WritebackState extends State<_WritebackSheet> {
  WritebackLimit get limit => widget.limit;
  late bool absolute = limit.absolute;
  late final input = TextEditingController(text: limit.current);
  @override
  void dispose() {
    input.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final c = widget.console;
    final l = c.l;
    final next = input.text;
    final valid = WritebackLimit.valid(next, absolute);
    final changed = absolute != limit.absolute || next != limit.current;
    final path = limit.path(absolute);
    final warning =
        absolute && c.d('meta.module') == '1' && c.d('meta.bytes_boot') != '1'
        ? l(
            'Chưa xác nhận module đang bật có thể khôi phục số byte. Dùng DoraCore Toolkit Boot 2.3 và kiểm tra module gốc có được ưu tiên không.',
            'Byte restoration at boot is unconfirmed. Use DoraCore Toolkit Boot 2.3 and check whether the original module takes precedence.',
          )
        : '';
    final note = l(
      'Kernel dùng một trong hai ngưỡng. Ghi giá trị mới sẽ đặt ngưỡng còn lại về 0. App lưu lựa chọn này cho lần áp dụng sau.',
      'The kernel uses one limit at a time. Setting one clears the other to 0. The app saves this choice for future use.',
    );
    return SafeArea(
      top: false,
      child: SingleChildScrollView(
        padding: EdgeInsets.fromLTRB(
          20,
          0,
          20,
          20 + MediaQuery.viewInsetsOf(context).bottom,
        ),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          mainAxisSize: MainAxisSize.min,
          children: [
            Text(limit.title(c.vi), style: strong(22)),
            const SizedBox(height: 12),
            Text(
              '${l("Hiện tại", "Current")}  ·  ${limit.display}',
              style: strong(17, color: context.accent),
            ),
            const SizedBox(height: 14),
            SegmentedButton<bool>(
              showSelectedIcon: false,
              segments: [
                ButtonSegment(
                  value: false,
                  label: Text(l('Tỷ lệ %', 'Ratio %')),
                ),
                ButtonSegment(value: true, label: Text(l('Số byte', 'Bytes'))),
              ],
              selected: {absolute},
              onSelectionChanged: (selection) {
                if (selection.single == absolute) return;
                setState(() {
                  absolute = selection.single;
                  input.text = absolute == limit.absolute ? limit.current : '';
                });
              },
            ),
            const SizedBox(height: 16),
            Text(path, style: TextStyle(color: context.dim)),
            const SizedBox(height: 14),
            TextField(
              key: const Key('writeback-value'),
              controller: input,
              keyboardType: TextInputType.number,
              onChanged: (_) => setState(() {}),
              decoration: InputDecoration(
                border: const OutlineInputBorder(),
                labelText: l('Giá trị mới', 'New value'),
                suffixText: absolute ? 'B' : '%',
                helperText: absolute ? '1 048 576 … 536 870 912 B' : '1 … 100%',
                helperMaxLines: 2,
                errorText: next.isNotEmpty && !valid
                    ? l('Giá trị ngoài phạm vi', 'Invalid value')
                    : null,
              ),
            ),
            if (absolute) ...[
              const SizedBox(height: 8),
              Wrap(
                spacing: 7,
                children: [
                  for (final n in [16, 32, 64, 128, 256, 512])
                    ChoiceChip(
                      label: Text('$n MiB'),
                      selected: next == '${n * _mib}',
                      showCheckmark: false,
                      onSelected: (_) =>
                          setState(() => input.text = '${n * _mib}'),
                    ),
                ],
              ),
            ],
            const SizedBox(height: 12),
            Text(note, style: TextStyle(color: context.dim)),
            if (warning.isNotEmpty) ...[
              const SizedBox(height: 10),
              Text(warning, style: TextStyle(color: context.heat)),
            ],
            const SizedBox(height: 14),
            FilledButton(
              key: const Key('writeback-review'),
              onPressed: !valid
                  ? null
                  : () async {
                      final value = absolute ? '$next B' : '$next%';
                      final ok = await confirm(
                        context,
                        c,
                        limit.title(c.vi),
                        changed
                            ? '$path\n\n${limit.display} → $value\n${limit.path(!absolute)} → 0\n\n$note\n$warning'
                            : '$path\n\n$value\n\n${l("Kiểm tra và lưu giá trị hiện tại mà không ghi lại vào kernel.", "Verify and save the active value without writing to the kernel again.")}\n$warning',
                      );
                      if (context.mounted && ok) {
                        Navigator.of(context).pop([
                          'writeback',
                          path,
                          next,
                          limit.ratio,
                          limit.bytes,
                        ]);
                      }
                    },
              child: Text(
                changed || !valid
                    ? l('Xem lại thay đổi', 'Review change')
                    : l('Lưu giá trị hiện tại', 'Save current value'),
              ),
            ),
          ],
        ),
      ),
    );
  }
}
