// SPDX-License-Identifier: GPL-2.0-only
import 'package:flutter/material.dart';
import 'parts.dart';

/// User-facing semantics of the multicast and discovery controls. The shell
/// independently checks the registry, target interface, and shared policy.
class NetworkSetting {
  const NetworkSetting(this.path, this.vi);
  final String path;
  final bool vi;
  String get leaf => path.split('/').last;
  String l(String vn, String en) => vi ? vn : en;
  bool get isDefault => path.contains('/conf/default/');
  bool get scoped =>
      path.startsWith('/proc/sys/net/') && path.contains('/conf/');
  bool get notification => leaf == 'arp_notify' || leaf == 'ndisc_notify';
  bool get eviction =>
      leaf == 'arp_evict_nocarrier' || leaf == 'ndisc_evict_nocarrier';
  bool get version =>
      leaf == 'force_igmp_version' || leaf == 'force_mld_version';
  bool get combined => scoped && (notification || eviction || version);
  bool get hasLabels =>
      combined || leaf == 'router_solicitations' || leaf == 'force_tllao';
  String get scope => isDefault
      ? l('Mặc định', 'Default')
      : path.split('/').reversed.elementAt(1);

  String label(String raw) {
    if (leaf == 'router_solicitations' && raw == '-1') {
      return l('Không giới hạn', 'Unlimited');
    }
    if (version) {
      if (raw == '0') return l('Tự động', 'Automatic');
      if (raw == '3' && leaf == 'force_igmp_version') {
        return l('Tự động (3)', 'Automatic (3)');
      }
      if (raw != '1' && raw != '2') return raw;
      return '${leaf == 'force_igmp_version' ? 'IGMP' : 'MLD'}v$raw';
    }
    if (notification || eviction || leaf == 'force_tllao') {
      if (raw == '0') return l('Tắt', 'Off');
      if (raw == '1') return l('Bật', 'On');
    }
    return raw;
  }

  String? get help => switch (leaf) {
    'igmp_max_memberships' || 'igmp_max_msf' || 'mld_max_msf' => l(
      'Giảm giới hạn có thể khiến ứng dụng không tham gia được nhóm mới hoặc thêm nguồn. Tăng giới hạn có thể dùng thêm bộ nhớ.',
      'Lower limits may prevent joining new groups or adding sources. Higher limits can use more memory.',
    ),
    'igmp_qrv' || 'mld_qrv' => l(
      'Mức cao có thể tăng lưu lượng. Bộ định tuyến có thể cung cấp hệ số khác cho từng giao diện.',
      'Higher values can increase traffic. Routers may supply a different value per interface.',
    ),
    'arp_notify' || 'ndisc_notify' => l(
      'Khi giao diện hoạt động trở lại hoặc đổi địa chỉ phần cứng, thiết bị có thể thông báo địa chỉ mới cho mạng.',
      'The device can announce its address when the link comes up or its hardware address changes.',
    ),
    'arp_evict_nocarrier' || 'ndisc_evict_nocarrier' => l(
      'Giữ bộ nhớ đệm có thể giúp khi chuyển điểm phát cùng mạng. Địa chỉ cũ có thể gây mất kết nối khi đổi mạng.',
      'Keeping the cache may help when roaming on one network. Stale entries can disrupt a network change.',
    ),
    'force_igmp_version' => l(
      'Phiên bản cũ hơn có thể được ưu tiên khi có truy vấn tương ứng. IGMPv3 dùng chế độ tự động.',
      'Older queries can select an earlier version. The IGMPv3 setting uses automatic mode.',
    ),
    'force_mld_version' => l(
      'Ép MLDv2 sẽ bỏ qua truy vấn MLDv1. MLDv1 không báo cáo theo nguồn.',
      'Forcing MLDv2 ignores MLDv1 queries. MLDv1 lacks source-specific reports.',
    ),
    'force_tllao' => l(
      'Kèm địa chỉ phần cứng của đích trong phản hồi NDP cho một thiết bị khi liên kết hỗ trợ.',
      'Include the target hardware address in unicast NDP replies on supported links.',
    ),
    'dad_transmits' => l(
      'Kiểm tra nhiều lần có thể làm chậm thời điểm địa chỉ IPv6 sẵn sàng.',
      'Extra checks can delay IPv6 address availability.',
    ),
    'router_solicitation_delay' => l(
      'Giới hạn thời gian chờ ngẫu nhiên khi kiểm tra địa chỉ. Đặt 0 để bỏ thời gian chờ ban đầu.',
      'Bounds the random wait for address checks. Zero removes the initial delay.',
    ),
    'router_solicitations' => l(
      '−1 cho phép thử lại không giới hạn. Đặt số lần thấp có thể làm máy bỏ lỡ bộ định tuyến khi mạng yếu.',
      '−1 allows unlimited retries. A low count can miss routers on unreliable links.',
    ),
    'router_probe_interval' => l(
      'Khoảng tối thiểu giữa các lần thăm dò bộ định tuyến chưa liên lạc được.',
      'Minimum interval between probes of an unreachable router.',
    ),
    _ => null,
  };

  String policy(String all) {
    if (notification) {
      return l('Bật nếu một trong hai mục bật.', 'On if either setting is on.');
    }
    if (eviction) {
      return l(
        'Chỉ bật khi cả hai mục đều bật.',
        'On only when both settings are on.',
      );
    }
    if (leaf == 'force_mld_version') {
      return all == '0'
          ? l(
              'Có thể chọn riêng theo giao diện.',
              'Per-interface selection is allowed.',
            )
          : l(
              'Giá trị chung được ưu tiên.',
              'The shared value takes precedence.',
            );
    }
    return l(
      'IGMPv1 được ưu tiên trước IGMPv2, rồi đến tự động.',
      'IGMPv1 takes priority over IGMPv2, then automatic mode.',
    );
  }
}

class NetworkPolicyCard extends StatelessWidget {
  const NetworkPolicyCard({
    super.key,
    required this.setting,
    required this.all,
    required this.selection,
  });
  final NetworkSetting setting;
  final String all;
  final String selection;

  @override
  Widget build(BuildContext context) {
    final l = setting.l;
    return Container(
      padding: const EdgeInsets.all(14),
      margin: const EdgeInsets.only(bottom: 12),
      decoration: BoxDecoration(
        color: context.page,
        borderRadius: BorderRadius.circular(16),
        border: Border.all(color: context.line),
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            children: [
              Icon(Icons.account_tree_outlined, size: 18, color: context.ice),
              const SizedBox(width: 8),
              Expanded(
                child: Text(
                  l('Xem trước cấu hình', 'Policy preview'),
                  style: strong(15),
                ),
              ),
            ],
          ),
          const SizedBox(height: 10),
          for (final entry in [
            ('conf/all', all),
            ('${setting.scope} · ${l("Đã chọn", "Selected")}', selection),
          ])
            Padding(
              padding: const EdgeInsets.symmetric(vertical: 4),
              child: Row(
                children: [
                  Expanded(
                    child: Text(
                      entry.$1,
                      style: strong(14, color: context.dim),
                    ),
                  ),
                  const SizedBox(width: 6),
                  Flexible(
                    child: Text(
                      setting.label(entry.$2),
                      textAlign: TextAlign.end,
                      style: strong(
                        14,
                        color: entry.$1 == 'conf/all'
                            ? context.text
                            : context.accent,
                      ),
                    ),
                  ),
                ],
              ),
            ),
          const Divider(height: 18),
          Text(
            setting.policy(all),
            style: TextStyle(color: context.dim, fontSize: 13),
          ),
        ],
      ),
    );
  }
}
