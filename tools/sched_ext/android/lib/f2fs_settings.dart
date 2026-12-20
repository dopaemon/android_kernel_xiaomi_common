// SPDX-License-Identifier: GPL-2.0-only
import 'package:flutter/material.dart';
import 'package:lucide_icons_flutter/lucide_icons.dart';

import 'kernel_index.dart';
import 'parts.dart';

const f2fsRoot = '/sys/fs/f2fs/';

String? f2fsLock(String state, bool vi) => switch (state) {
  'ready' => null,
  'ro' =>
    vi
        ? 'Phân vùng đang được gắn chỉ đọc.'
        : 'This volume is mounted read-only.',
  'inactive' =>
    vi
        ? 'Chỉ chỉnh ngưỡng tuổi sau khi ATGC hoạt động.'
        : 'The age threshold requires active ATGC.',
  'atgc' =>
    vi ? 'Phân vùng chưa bật ATGC.' : 'ATGC is disabled on this volume.',
  'compress' =>
    vi ? 'Bộ nhớ đệm nén chưa bật.' : 'Compressed cache is disabled.',
  'age' =>
    vi
        ? 'Cần bật bộ đệm tuổi dữ liệu và dùng 6 nhật ký.'
        : 'Requires age extent caching and six active logs.',
  'logs6' => vi ? 'Cần dùng đủ 6 nhật ký.' : 'Requires six active logs.',
  'gc' =>
    vi ? 'Luồng dọn rác đang tắt.' : 'The garbage collection worker is off.',
  'discard' =>
    vi ? 'Phân vùng chưa bật thu hồi khối.' : 'Discard is off on this volume.',
  'block' =>
    vi ? 'Cần bật thu hồi theo từng khối.' : 'Requires block-level discard.',
  'nocp' => vi ? 'Checkpoint đang tắt.' : 'Checkpoints are disabled.',
  _ => throw const ExploreFailure('incomplete'),
};

final _identity = RegExp(
  r'^f2fs=[0-9]+:[0-9]+:[1-9][0-9]*:[0-9]+:[1-9][0-9]*:[1-9][0-9]*:'
  r'(rw|ro)(,discard)?(,block)?(,compress)?(,age)?(,logs6)?(,atgc)?(,gc|,merge)?(,nocp)?(,active)?$',
);

NodeReading decodeF2fs(String value, Map<String, String> data) {
  final pin = data['DC_PIN'];
  final state = data['DC_F2FS'];
  if (pin == null ||
      !_identity.hasMatch(pin) ||
      state == null ||
      (pin.contains(':ro') != (state == 'ro'))) {
    throw const ExploreFailure('incomplete');
  }
  f2fsLock(state, false);
  return NodeReading(value, pin: pin, fsState: state);
}

String? f2fsHelp(String path, bool vi, String? pin) {
  if (!path.startsWith(f2fsRoot)) return null;
  final name = path.split('/').last;
  if (name.startsWith('atgc_') && !(pin ?? '').endsWith(',active')) {
    return vi
        ? 'Kernel sẽ dùng giá trị này khi ATGC bắt đầu dọn rác theo tuổi dữ liệu.'
        : 'This value takes effect when age-based garbage collection starts.';
  }
  if (name.contains('discard')) {
    return vi
        ? 'Thu hồi khối thường xuyên có thể tăng độ trễ ghi.'
        : 'Frequent discard can increase write latency.';
  }
  return switch (name) {
    'iostat_enable' =>
      vi
          ? 'Tắt thống kê sẽ xóa bộ đếm I/O của phân vùng này. Bật lại không khôi phục số liệu.'
          : 'Turning statistics off clears I/O counters for this volume. Turning them back on cannot restore the counts.',
    'cp_interval' =>
      vi
          ? 'Đây là ngưỡng thời gian kiểm tra checkpoint, không bảo đảm dữ liệu được ghi xuống ổ đúng chu kỳ.'
          : 'This interval controls checkpoint checks. It does not guarantee a periodic flush.',
    'gc_urgent_sleep_time' =>
      vi
          ? 'Chỉ áp dụng khi kernel dọn rác khẩn cấp.'
          : 'Used during urgent garbage collection only.',
    'hot_data_age_threshold' || 'warm_data_age_threshold' =>
      vi
          ? 'Tuổi tính theo số khối đã ghi. Ngưỡng nóng phải nhỏ hơn ngưỡng ấm.'
          : 'Age is measured in blocks written. The hot threshold must be below the warm threshold.',
    _ => null,
  };
}

class F2fsCard extends StatelessWidget {
  const F2fsCard({
    super.key,
    required this.path,
    required this.reading,
    required this.editable,
    required this.vi,
  });
  final String path;
  final NodeReading reading;
  final bool vi, editable;

  @override
  Widget build(BuildContext context) {
    final flags = reading.pin!.split(':').last.split(',');
    final reason =
        f2fsLock(reading.fsState!, vi) ??
        (editable
            ? null
            : vi
            ? 'Quyền ghi hoặc giá trị hiện tại nằm ngoài phạm vi hỗ trợ.'
            : 'Read-only mode or unsupported current value.');
    final color = reason == null ? context.ice : context.heat;
    final details = [
      if (flags.contains('merge')) 'GC merge',
      if (flags.contains('gc')) vi ? 'Dọn rác nền' : 'Background GC',
      if (flags.contains('discard'))
        flags.contains('block')
            ? (vi ? 'Thu hồi theo khối' : 'Block discard')
            : 'Discard',
      if (flags.contains('compress')) vi ? 'Bộ đệm nén' : 'Compressed cache',
      if (flags.contains('age')) vi ? 'Tuổi dữ liệu' : 'Age cache',
      if (flags.contains('active'))
        'ATGC'
      else if (flags.contains('atgc'))
        vi ? 'ATGC chờ' : 'ATGC pending',
    ];
    return Container(
      margin: const EdgeInsets.only(bottom: 14),
      padding: const EdgeInsets.all(14),
      decoration: BoxDecoration(
        color: color.withValues(alpha: .07),
        border: Border.all(color: color.withValues(alpha: .3)),
        borderRadius: BorderRadius.circular(14),
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            children: [
              Icon(
                reason == null
                    ? LucideIcons.hardDrive
                    : LucideIcons.lockKeyhole,
                color: color,
                size: 18,
              ),
              const SizedBox(width: 9),
              Expanded(
                child: Text(
                  '${path.split('/')[4]} · ${reason != null ? (vi ? 'Chỉ xem' : 'View only') : (vi ? 'Đọc và ghi' : 'Read/write')}',
                  style: strong(16, color: color),
                ),
              ),
            ],
          ),
          if (reason != null || details.isNotEmpty) ...[
            const SizedBox(height: 7),
            Text(
              reason ?? details.join('  ·  '),
              style: TextStyle(color: context.text, height: 1.4),
            ),
          ],
        ],
      ),
    );
  }
}
