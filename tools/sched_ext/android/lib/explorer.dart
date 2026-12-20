// SPDX-License-Identifier: GPL-2.0-only
import 'dart:async';

import 'package:flutter/material.dart';
import 'package:flutter/foundation.dart' show compute;
import 'package:lucide_icons_flutter/lucide_icons.dart';
import 'console.dart';
import 'kernel_index.dart';
import 'parts.dart';
import 'network_settings.dart';
import 'game_settings.dart';
import 'f2fs_settings.dart';
import 'writeback.dart';

Future<void> openExplorer(
  BuildContext context,
  Console c,
  void Function(String) go, {
  String? group,
  String query = '',
}) async {
  final target = await Navigator.of(context).push(
    MaterialPageRoute<String>(
      builder: (_) => KernelExplorer(c, group: group, query: query),
    ),
  );
  if (context.mounted && target != null) go(target);
}

class KernelExplorer extends StatefulWidget {
  const KernelExplorer(this.console, {super.key, this.group, this.query = ''});
  final String query;
  final Console console;
  final String? group;
  @override
  State<KernelExplorer> createState() => _ExplorerState();
}

enum _Filter { all, writable, editor, action, metadata, delay }

class _ExplorerState extends State<KernelExplorer> {
  Console get c => widget.console;
  String l(String vi, String en) => c.l(vi, en);
  final search = TextEditingController();
  final scroll = ScrollController();
  KernelIndex? index;
  Dataset selected = Dataset.controls;
  List<EntryData> rows = [], visible = [];
  String? group;
  Timer? debounce;
  bool loading = true, partial = false, device = false;
  bool exporting = false, probing = false;
  bool checkingDelays = false, delaysPartial = false, readyOnly = false;
  String delayError = '';
  int delayCount = 0;
  int delayReady = 0;
  int delayChecked = 0;
  _Filter mode = _Filter.all;
  String failure = '';
  int revision = 0;

  @override
  void initState() {
    super.initState();
    group = widget.group;
    search.text = widget.query;
    load();
  }

  @override
  void dispose() {
    debounce?.cancel();
    scroll.dispose();
    search.dispose();
    super.dispose();
  }

  Future<void> load() async {
    final token = ++revision;
    final source = selected;
    setState(() {
      loading = true;
      failure = '';
      partial = false;
      device = false;
      delayCount = delayReady = delayChecked = 0;
      checkingDelays = delaysPartial = readyOnly = false;
      delayError = '';
      rows = [];
      visible = [];
    });
    try {
      final catalog = await c.loadIndex();
      if (!mounted || token != revision) return;
      index = catalog;
      if (!source.live) {
        rows = catalog.datasets[source]!;
      } else if (c.root) {
        // A new selection supersedes any other waiting selection. Let the
        // current native scan finish without holding up the offline index.
        await c.whenIdle();
        if (!mounted || token != revision) return;
        final result = await c.scan(source);
        if (!mounted || token != revision) return;
        rows = result.items;
        if (source == Dataset.sys) {
          delayCount = rows.where((r) => r.delayRule != null).length;
          if (delayCount == 0 && mode == _Filter.delay) mode = _Filter.all;
        }
        partial = result.partial;
        device = true;
      } else if (source == Dataset.controls) {
        rows = catalog.templates;
      }
    } catch (e) {
      if (!mounted || token != revision) return;
      failure = e is ExploreFailure ? e.code : 'incomplete';
    }
    if (mounted && token == revision) {
      loading = false;
      filter();
    }
  }

  Future<void> checkDelays() async {
    if (!device || selected != Dataset.sys || checkingDelays || !c.root) return;
    final owner = c;
    final token = revision;
    setState(() {
      checkingDelays = true;
      delayError = '';
    });
    DelayScan? scan;
    try {
      await owner.whenIdle();
      if (!mounted || token != revision) return;
      scan = await owner.checkAutosuspend();
    } catch (error) {
      if (!mounted || token != revision) return;
      delayError = problem(owner, error.toString());
    }
    if (!mounted || token != revision) return;
    if (!owner.root) {
      await load();
      return;
    }
    final results = scan?.status ?? const <String, DelayStatus>{};
    var checked = 0, ready = 0;
    final updated = List<EntryData>.of(rows);
    for (var i = 0; i < updated.length; i++) {
      final row = updated[i];
      if (row.delayRule == null) continue;
      final status = results[row.name] ?? DelayStatus.unchecked;
      if (status != DelayStatus.unchecked) checked++;
      if (status == DelayStatus.ready) ready++;
      updated[i] = row.withDelayStatus(status);
    }
    rows = updated;
    checkingDelays = false;
    delayReady = ready;
    delayChecked = checked;
    delaysPartial = scan != null && (scan.partial || checked != delayCount);
    if (ready == 0 || mode == _Filter.delay) readyOnly = ready > 0;
    filter();
  }

  String delayLabel(DelayStatus status) => switch (status) {
    DelayStatus.unchecked => l('Chưa kiểm tra', 'Unchecked'),
    DelayStatus.ready => l('Đọc được', 'Readable'),
    DelayStatus.unavailable => l('Không đọc được', 'Read unavailable'),
    DelayStatus.outside => l('Ngoài khoảng chỉnh', 'Outside limits'),
  };

  bool get grouped =>
      selected == Dataset.controls ||
      mode == _Filter.editor ||
      mode == _Filter.metadata;

  String? rowGroup(EntryData row) =>
      mode == _Filter.metadata ? row.metadataGroup?.name : row.editorGroup;

  bool matchesMode(EntryData row) => switch (mode) {
    _Filter.all => true,
    _Filter.writable => row.writable,
    _Filter.editor => row.hasEditor,
    _Filter.action => row.action != null,
    _Filter.metadata => row.metadataGroup != null,
    _Filter.delay => row.delayRule != null && (!readyOnly || row.hasEditor),
  };

  void filter() {
    final needle = search.text.trim().toLowerCase();
    if (scroll.hasClients) scroll.jumpTo(0);
    setState(() {
      visible = needle.isEmpty && mode == _Filter.all && group == null
          ? rows
          : rows
                .where(
                  (row) =>
                      matchesMode(row) &&
                      (group == null || rowGroup(row) == group) &&
                      row.contains(needle),
                )
                .toList();
    });
  }

  void choose(Dataset dataset) {
    if (selected == dataset) return;
    debounce?.cancel();
    search.clear();
    selected = dataset;
    group = null;
    mode = _Filter.all;
    load();
  }

  String groupName(String id) => switch (id) {
    'cpu' => 'CPU',
    'gpu' => 'GPU',
    'memory' => l('Bộ nhớ', 'Memory'),
    'network' => c.t('network'),
    'battery' => c.t('battery'),
    'input' => l('Thiết bị nhập', 'Input'),
    'display' => c.t('display'),
    'system' => c.t('system'),
    'game' => l('Trò chơi', 'Gaming'),
    'storage' => c.t('storage'),
    _ => id,
  };

  String filterLabel(String id) => mode == _Filter.metadata
      ? MetadataGroup.values.byName(id).title(c.vi)
      : groupName(id);

  Future<void> selectGroup() async {
    final token = revision;
    final counts = <String, int>{};
    final needle = search.text.trim().toLowerCase();
    for (final row in rows) {
      if (!row.contains(needle) || !matchesMode(row)) continue;
      final id = rowGroup(row);
      if (id != null) counts[id] = (counts[id] ?? 0) + 1;
    }
    final groups = counts.keys.toList()
      ..sort(
        (a, b) => mode == _Filter.metadata
            ? counts[b]!.compareTo(counts[a]!)
            : a.compareTo(b),
      );
    final result = await pick(
      context,
      mode == _Filter.metadata
          ? l('Loại tệp chưa hỗ trợ', 'Unsupported file types')
          : l('Nhóm tinh chỉnh', 'Control group'),
      {
        'all': l('Tất cả', 'All'),
        for (final id in groups) id: '${filterLabel(id)}  ·  ${counts[id]}',
      },
      group ?? 'all',
    );
    if (!mounted || token != revision || result == null) return;
    group = result == 'all' ? null : result;
    filter();
  }

  Future<void> sections() async {
    final selection = await showModalBottomSheet<Dataset>(
      context: context,
      useSafeArea: true,
      isScrollControlled: true,
      builder: (context) => SafeArea(
        child: SingleChildScrollView(
          child: Padding(
            padding: const EdgeInsets.fromLTRB(18, 0, 18, 18),
            child: Column(
              mainAxisSize: MainAxisSize.min,
              children: [
                for (final live in [true, false]) ...[
                  Section(
                    live
                        ? l('Trên thiết bị', 'On device')
                        : l('Bản build và mã nguồn', 'Build and source'),
                  ),
                  Panel(
                    children: [
                      for (final ds in Dataset.values.where(
                        (d) => d.live == live,
                      ))
                        Entry(
                          ds.label(c.vi),
                          icon: ds == selected
                              ? LucideIcons.circleCheck
                              : iconFor(ds),
                          value: live
                              ? null
                              : index?.datasets[ds]?.length.toString(),
                          onTap: () => Navigator.pop(context, ds),
                        ),
                    ],
                  ),
                ],
              ],
            ),
          ),
        ),
      ),
    );
    if (mounted && selection != null) choose(selection);
  }

  IconData iconFor(Dataset ds) => switch (ds) {
    Dataset.controls => LucideIcons.slidersHorizontal,
    Dataset.built || Dataset.config => LucideIcons.settings2,
    Dataset.packaged || Dataset.modules => LucideIcons.boxes,
    Dataset.source => LucideIcons.fileCode2,
    _ => LucideIcons.folderTree,
  };

  Future<void> exportVisible() async {
    if (exporting || visible.isEmpty || index == null) return;
    debounce?.cancel();
    filter();
    if (visible.isEmpty) return;
    final snapshot = (
      dataset: selected,
      revision: index!.revisionFor(selected),
      device: device,
      partial: partial,
      total: rows.length,
      rows: visible,
    );
    final owner = c;
    setState(() => exporting = true);
    try {
      final report = await compute(encodeReport, snapshot);
      if (!mounted || ModalRoute.of(context)?.isCurrent != true) return;
      await owner.exportInventory(report);
    } on Exception {
      owner.feedback?.call(
        '',
        owner.l('Không thể xuất danh sách.', 'Could not export inventory.'),
      );
    } finally {
      if (mounted) setState(() => exporting = false);
    }
  }

  String get description {
    if (failure.isNotEmpty) return problem(c, failure);
    if (selected == Dataset.qemu) {
      return l(
        'DoraCore 6.6.166-rc1 · 2 vCPU. Dữ liệu QEMU chỉ để tra cứu, không phản ánh phần cứng máy bạn.',
        'DoraCore 6.6.166-rc1 · 2 vCPUs. Read-only QEMU snapshot. Device hardware may differ.',
      );
    }
    if (!selected.live) {
      final rev = index?.revisionFor(selected).substring(0, 12) ?? '';
      return selected == Dataset.source
          ? l(
              'Mã nguồn · $rev. Khai báo có thể thuộc driver chưa được build.',
              'Source · $rev. Declarations can belong to drivers excluded from this build.',
            )
          : l(
              'Bản build mayfly · $rev. Có thể khác kernel đang chạy.',
              'Mayfly build · $rev. The running kernel may differ.',
            );
    }
    if (!device) {
      return selected == Dataset.controls
          ? l(
              'Danh mục hỗ trợ. Kết nối root để kiểm tra trên thiết bị.',
              'Supported controls. Connect root to check this device.',
            )
          : l(
              'Cần quyền root trên kernel DoraCore.',
              'Root on a DoraCore kernel is required.',
            );
    }
    if (partial) {
      return l(
        'Kết quả chưa đầy đủ. Một số đường dẫn bị giới hạn.',
        'Partial scan. Some paths were unavailable.',
      );
    }
    if (selected == Dataset.controls) {
      return l(
        'Thay đổi tạm thời. Mỗi lần ghi cần xác nhận.',
        'Session changes. Confirm each write.',
      );
    }
    if (selected.paths) {
      return l(
        'Quyền ghi của file chưa đảm bảo driver chấp nhận giá trị.',
        'Write permission does not guarantee that a driver will accept changes.',
      );
    }
    return c.d('info.kernel');
  }

  @override
  Widget build(BuildContext context) {
    final names = [
      Dataset.controls,
      Dataset.sys,
      Dataset.sysctl,
      Dataset.qemu,
      Dataset.built,
    ];
    if (widget.group == 'game') {
      return Scaffold(
        appBar: AppBar(
          title: Text(l('Trò chơi', 'Gaming'), style: strong(20)),
          centerTitle: true,
          actions: [
            IconButton(
              onPressed: loading ? null : load,
              tooltip: l('Quét lại', 'Refresh'),
              icon: const Icon(LucideIcons.refreshCw),
            ),
          ],
        ),
        body: SafeArea(
          child: Center(
            child: ConstrainedBox(
              constraints: const BoxConstraints(maxWidth: 680),
              child: GameControls(
                vi: c.vi,
                rows: visible,
                live: device,
                loading: loading,
                description: description,
                connectionError: c.error,
                onConnect: c.busy
                    ? null
                    : () async {
                        setState(() => loading = true);
                        await c.refresh(connect: true);
                        if (mounted) load();
                      },
                onSelect: inspect,
              ),
            ),
          ),
        ),
      );
    }
    return Scaffold(
      appBar: AppBar(
        title: Text(l('Khám phá kernel', 'Kernel explorer'), style: strong(20)),
        centerTitle: true,
        actions: [
          IconButton(
            onPressed: loading ? null : load,
            tooltip: l('Quét lại', 'Refresh'),
            icon: const Icon(LucideIcons.refreshCw, size: 20),
          ),
        ],
      ),
      body: SafeArea(
        child: Center(
          child: ConstrainedBox(
            constraints: const BoxConstraints(maxWidth: 720),
            child: CustomScrollView(
              controller: scroll,
              slivers: [
                SliverToBoxAdapter(
                  child: Padding(
                    padding: const EdgeInsets.fromLTRB(16, 6, 16, 0),
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.stretch,
                      children: [
                        Material(
                          color: context.paper,
                          borderRadius: BorderRadius.circular(15),
                          child: InkWell(
                            onTap: sections,
                            borderRadius: BorderRadius.circular(15),
                            key: const Key('datasets'),
                            child: Padding(
                              padding: const EdgeInsets.all(15),
                              child: Row(
                                children: [
                                  Icon(
                                    iconFor(selected),
                                    color: context.accent,
                                  ),
                                  const SizedBox(width: 11),
                                  Expanded(
                                    child: Text(
                                      selected.label(c.vi),
                                      style: strong(19),
                                    ),
                                  ),
                                  Text(
                                    l('Đổi mục', 'Browse'),
                                    style: strong(13, color: context.accent),
                                  ),
                                  const SizedBox(width: 5),
                                  Icon(
                                    LucideIcons.chevronDown,
                                    size: 17,
                                    color: context.accent,
                                  ),
                                ],
                              ),
                            ),
                          ),
                        ),
                        const SizedBox(height: 8),
                        Wrap(
                          alignment: WrapAlignment.center,
                          spacing: 5,
                          runSpacing: 0,
                          children: [
                            for (final option in names)
                              ChoiceChip(
                                key: Key('tab-${option.name}'),
                                showCheckmark: false,
                                labelPadding: const EdgeInsets.symmetric(
                                  horizontal: 5,
                                ),
                                padding: const EdgeInsets.symmetric(
                                  horizontal: 2,
                                  vertical: 7,
                                ),
                                label: Text(
                                  option == Dataset.qemu
                                      ? 'QEMU'
                                      : option.label(c.vi),
                                  style: strong(
                                    12,
                                    color: option == selected
                                        ? context.scheme.onPrimary
                                        : context.dim,
                                  ),
                                ),
                                selected: option == selected,
                                selectedColor: context.accent,
                                onSelected: (_) => choose(option),
                              ),
                          ],
                        ),
                        if (!loading) ...[
                          Note(description),
                          if (!c.root && selected.live && index != null)
                            TextButton.icon(
                              key: const Key('qemu-read-only'),
                              onPressed: () => choose(Dataset.qemu),
                              icon: const Icon(LucideIcons.database, size: 17),
                              label: Text(
                                l(
                                  'Tra cứu QEMU không cần root',
                                  'Browse QEMU without root',
                                ),
                              ),
                            ),
                          if (selected.live && !c.root) ...[
                            if (c.error.isNotEmpty)
                              Text(
                                c.error,
                                style: TextStyle(color: context.heat),
                              ),
                            FilledButton.icon(
                              onPressed: c.busy
                                  ? null
                                  : () async {
                                      setState(() => loading = true);
                                      await c.refresh(connect: true);
                                      if (mounted) load();
                                    },
                              icon: const Icon(LucideIcons.keyRound, size: 17),
                              label: Text(l('Kết nối root', 'Connect root')),
                            ),
                            const SizedBox(height: 10),
                          ],
                        ],
                        TextField(
                          controller: search,
                          onChanged: (s) {
                            debounce?.cancel();
                            debounce = Timer(
                              const Duration(milliseconds: 180),
                              filter,
                            );
                          },
                          decoration: InputDecoration(
                            filled: true,
                            fillColor: context.paper,
                            hintText: l(
                              'Tìm tên hoặc đường dẫn',
                              'Search names or paths',
                            ),
                            prefixIcon: const Icon(
                              LucideIcons.search,
                              size: 19,
                            ),
                            suffixIcon: ValueListenableBuilder(
                              valueListenable: search,
                              builder: (context, value, child) =>
                                  value.text.isEmpty
                                  ? const SizedBox.shrink()
                                  : IconButton(
                                      onPressed: () {
                                        search.clear();
                                        filter();
                                      },
                                      tooltip: l(
                                        'Xóa tìm kiếm',
                                        'Clear search',
                                      ),
                                      icon: const Icon(LucideIcons.x, size: 18),
                                    ),
                            ),
                            border: OutlineInputBorder(
                              borderRadius: BorderRadius.circular(15),
                              borderSide: BorderSide.none,
                            ),
                          ),
                        ),
                        const SizedBox(height: 9),
                        Wrap(
                          alignment: grouped
                              ? WrapAlignment.spaceBetween
                              : WrapAlignment.center,
                          crossAxisAlignment: WrapCrossAlignment.center,
                          children: [
                            Row(
                              mainAxisSize: MainAxisSize.min,
                              children: [
                                Text(
                                  '${visible.length} / ${rows.length}',
                                  style: strong(15, color: context.dim),
                                ),
                                IconButton(
                                  key: const Key('export-results'),
                                  tooltip: l(
                                    'Lưu kết quả lọc thành JSON',
                                    'Save filtered results as JSON',
                                  ),
                                  onPressed:
                                      loading ||
                                          exporting ||
                                          visible.isEmpty ||
                                          c.busy
                                      ? null
                                      : exportVisible,
                                  icon: exporting
                                      ? const SizedBox.square(
                                          dimension: 15,
                                          child: CircularProgressIndicator(
                                            strokeWidth: 2,
                                          ),
                                        )
                                      : const Icon(
                                          LucideIcons.download,
                                          size: 18,
                                        ),
                                ),
                              ],
                            ),
                            if (grouped && index != null && !loading)
                              TextButton.icon(
                                key: Key(
                                  mode == _Filter.metadata
                                      ? 'metadata-group'
                                      : 'control-group',
                                ),
                                onPressed: selectGroup,
                                label: Text(
                                  group == null
                                      ? l('Tất cả nhóm', 'All groups')
                                      : filterLabel(group!),
                                ),
                                icon: const Icon(
                                  LucideIcons.listFilter,
                                  size: 17,
                                ),
                              ),
                          ],
                        ),
                        if (selected != Dataset.controls &&
                            selected.paths &&
                            (device || selected == Dataset.qemu))
                          Wrap(
                            spacing: 5,
                            alignment: WrapAlignment.center,
                            children: [
                              for (final (key, option, title) in [
                                (
                                  'write-bit',
                                  _Filter.writable,
                                  l('Có bit ghi', 'Write bit'),
                                ),
                                (
                                  'has-editor',
                                  _Filter.editor,
                                  l('Có trình chỉnh', 'Has editor'),
                                ),
                                if (selected == Dataset.sys ||
                                    selected == Dataset.qemu)
                                  (
                                    'actions',
                                    _Filter.action,
                                    l('Lệnh SLUB', 'SLUB actions'),
                                  ),
                                (
                                  'metadata',
                                  _Filter.metadata,
                                  l('Chưa hỗ trợ', 'Unsupported'),
                                ),
                                if (selected == Dataset.sys && delayCount > 0)
                                  (
                                    'delay-filter',
                                    _Filter.delay,
                                    l('Tự ngủ', 'Autosuspend'),
                                  ),
                              ])
                                FilterChip(
                                  key: Key(key),
                                  selected: mode == option,
                                  showCheckmark: false,
                                  labelPadding: const EdgeInsets.symmetric(
                                    horizontal: 3,
                                  ),
                                  padding: const EdgeInsets.symmetric(
                                    horizontal: 2,
                                    vertical: 6,
                                  ),
                                  label: Text(title, style: strong(12)),
                                  onSelected: (active) {
                                    mode = active ? option : _Filter.all;
                                    group = null;
                                    filter();
                                  },
                                ),
                            ],
                          ),
                        if (selected == Dataset.sys &&
                            mode == _Filter.delay &&
                            device)
                          _DelayPanel(
                            vi: c.vi,
                            checking: checkingDelays,
                            readyOnly: readyOnly,
                            ready: delayReady,
                            checked: delayChecked,
                            total: delayCount,
                            partial: delaysPartial || partial,
                            failure: delayError,
                            onCheck: checkDelays,
                            onFilter: (value) {
                              readyOnly = value;
                              filter();
                            },
                          ),
                        if (mode == _Filter.action)
                          Note(
                            l(
                              'Lệnh một lần cho từng cache. Kiểm tra cache cần bật gỡ lỗi SLUB.',
                              'One operation per cache. Validation requires SLUB debugging.',
                            ),
                          ),
                        if (mode == _Filter.metadata)
                          Note(
                            l(
                              'Tệp có bit đọc và ghi nhưng chưa có trình chỉnh. Chạm để xem chi tiết.',
                              'Read/write bits present without an editor. Tap for details.',
                            ),
                          ),
                        if (loading)
                          const Padding(
                            padding: EdgeInsets.symmetric(vertical: 24),
                            child: LinearProgressIndicator(),
                          )
                        else if (failure.isNotEmpty)
                          OutlinedButton(
                            onPressed: load,
                            child: Text(l('Thử lại', 'Try again')),
                          )
                        else if (visible.isEmpty && (!selected.live || device))
                          Note(
                            l('Không có mục phù hợp.', 'No matching entries.'),
                          ),
                      ],
                    ),
                  ),
                ),
                SliverPadding(
                  padding: const EdgeInsets.fromLTRB(16, 7, 16, 24),
                  sliver: SliverList.builder(
                    itemCount: visible.length,
                    itemBuilder: (context, i) {
                      final row = visible[i];
                      final rule = row.rule;
                      final label = row.linkedPath != null
                          ? '${row.detail} → ${row.controlPath.split("/").last}'
                          : row.delayStatus != null
                          ? '${row.name.split("/power/").first.split("/").last} · ${delayLabel(row.delayStatus!)}'
                          : row.powerDevice != null
                          ? '${row.powerDevice} · ${rule!.name(c.vi)}'
                          : device &&
                                rule != null &&
                                row.name.startsWith(f2fsRoot)
                          ? '${row.name.split("/")[4]} · ${rule.name(c.vi)}'
                          : row.diskName != null
                          ? '${row.diskName} · ${rule!.name(c.vi)}'
                          : row.interfaceName != null
                          ? '${row.interfaceName} · ${rule!.name(c.vi)}'
                          : row.queueLabel != null
                          ? '${row.queueLabel} · ${rule!.name(c.vi)}'
                          : rule?.name(c.vi) ??
                                row.action?.title(c.vi) ??
                                (selected.paths ? row.detail : row.name);
                      final detail = selected.paths
                          ? row.displayPath
                          : row.detail;
                      final enabled =
                          device &&
                          (row.hasEditor || row.action != null) &&
                          c.root;
                      return Material(
                        borderRadius: BorderRadius.vertical(
                          top: i == 0 ? const Radius.circular(15) : Radius.zero,
                          bottom: i == visible.length - 1
                              ? const Radius.circular(15)
                              : Radius.zero,
                        ),
                        clipBehavior: Clip.antiAlias,
                        color: context.paper,
                        child: InkWell(
                          onTap: () => inspect(row),
                          child: Container(
                            padding: const EdgeInsets.symmetric(
                              vertical: 13,
                              horizontal: 13,
                            ),
                            decoration: BoxDecoration(
                              border: Border(
                                bottom: BorderSide(color: context.line),
                              ),
                            ),
                            child: Column(
                              crossAxisAlignment: CrossAxisAlignment.start,
                              children: [
                                Row(
                                  children: [
                                    Expanded(
                                      child: Text(
                                        label,
                                        maxLines: 3,
                                        overflow: TextOverflow.ellipsis,
                                        style: strong(
                                          15,
                                          weight: FontWeight.w600,
                                        ),
                                      ),
                                    ),
                                    const SizedBox(width: 8),
                                    ConstrainedBox(
                                      constraints: BoxConstraints(
                                        maxWidth:
                                            MediaQuery.sizeOf(context).width *
                                            .25,
                                      ),
                                      child: Text(
                                        selected == Dataset.controls && !device
                                            ? groupName(row.tag)
                                            : row.tag,
                                        maxLines: 1,
                                        overflow: TextOverflow.ellipsis,
                                        style: strong(
                                          12,
                                          color: enabled || !selected.live
                                              ? context.accent
                                              : context.dim,
                                        ),
                                      ),
                                    ),
                                    const SizedBox(width: 6),
                                    Icon(
                                      row.action != null
                                          ? LucideIcons.zap
                                          : enabled
                                          ? LucideIcons.pencil
                                          : LucideIcons.chevronRight,
                                      size: 15,
                                      color: enabled
                                          ? context.accent
                                          : context.dim,
                                    ),
                                  ],
                                ),
                                if (detail.isNotEmpty)
                                  Padding(
                                    padding: const EdgeInsets.only(top: 5),
                                    child: Text(
                                      detail,
                                      maxLines: 3,
                                      overflow: TextOverflow.ellipsis,
                                      style: TextStyle(
                                        color: context.dim,
                                        fontSize: 12.5,
                                      ),
                                    ),
                                  ),
                              ],
                            ),
                          ),
                        ),
                      );
                    },
                  ),
                ),
              ],
            ),
          ),
        ),
      ),
    );
  }

  String metadataReason(EntryData row) {
    if (!row.writable) {
      return l('Tệp không có bit ghi.', 'No write bit is set.');
    }
    if (!row.readable) {
      return l(
        'Tệp chỉ ghi. App không thể đối chiếu giá trị cũ.',
        'Write-only file. The app cannot compare the previous value.',
      );
    }
    if (const {
      '/proc/sys/walt/sched_idle_enough',
      '/proc/sys/walt/sched_cluster_util_thres_pct',
    }.contains(row.name)) {
      return l(
        'Đọc mục này có thể ghi đè các ngưỡng từng cụm CPU. Dùng mục có đuôi _clust.',
        'Reading this setting can overwrite per-cluster thresholds. Use the _clust entry.',
      );
    }
    if (row.name == '/sys/power/pm_freeze_timeout' ||
        row.name.endsWith('/dm/rq_based_seq_io_merge_deadline')) {
      return l(
        'Kernel này nhận lệnh ghi nhưng giữ nguyên giá trị.',
        'This kernel accepts writes here but keeps the value unchanged.',
      );
    }
    if (row.delayStatus == DelayStatus.unavailable) {
      return l(
        'Không đọc được độ trễ trong lần kiểm tra này. Có thể kiểm tra lại trong Tự ngủ.',
        'The delay could not be read during this check. Retry under Autosuspend.',
      );
    }
    if (row.delayStatus == DelayStatus.outside) {
      return l(
        'Driver cho đọc nhưng giá trị ngoài khoảng −1 đến 60.000 ms. App không ghi đè.',
        'The delay is readable but outside −1 to 60,000 ms. Editing is disabled.',
      );
    }
    if (row.name.endsWith('/power/autosuspend_delay_ms')) {
      if (selected == Dataset.sys && row.delayRule == null) {
        return l(
          'Thiếu thông tin thiết bị hợp lệ trong lần quét này. Kiểm tra đường dẫn và tệp uevent của thiết bị.',
          'Device evidence is missing. Check the path and the device uevent entry in this scan.',
        );
      }
      return selected == Dataset.qemu
          ? l(
              'Driver trên QEMU không cho đọc độ trễ tự ngủ ở đường dẫn này.',
              'This QEMU device rejected the autosuspend delay read.',
            )
          : l(
              'Chọn Tự ngủ rồi nhấn Kiểm tra để tìm thiết bị cho phép đọc độ trễ.',
              'Select Autosuspend and tap Check to find devices with readable delays.',
            );
    }
    if (row.name.endsWith('/uevent')) {
      return l(
        'Ghi vào đây sẽ phát sự kiện thiết bị cho hệ thống.',
        'A write here sends a device event to the system.',
      );
    }
    if (row.name.startsWith('/sys/kernel/slab/') &&
        row.detail == 'skip_kfence') {
      return l(
        'Mục này thay đổi phạm vi kiểm tra bộ nhớ của KFENCE. App giữ nguyên cấu hình kernel.',
        'This changes KFENCE memory checking. The app preserves the kernel setting.',
      );
    }
    if (row.name.startsWith('/sys/devices/virtual/bdi/') &&
        const {
          'min_ratio',
          'max_ratio',
          'min_bytes',
          'max_bytes',
        }.contains(row.detail)) {
      return l(
        'Ưu tiên min_ratio_fine và max_ratio_fine của cùng thiết bị để tránh làm tròn hoặc phụ thuộc bộ nhớ hiện tại.',
        'Use min_ratio_fine and max_ratio_fine on this device to avoid rounding and memory-dependent readings.',
      );
    }
    if (row.name.startsWith('/proc/sys/net/') &&
        row.name.contains('/conf/all/') &&
        (row.detail.endsWith('_unsolicited_report_interval') ||
            row.detail.startsWith('router_solicitation') &&
                row.detail.endsWith('interval'))) {
      return l(
        'Bộ hẹn giờ này dùng cấu hình của từng giao diện. Tìm cùng tên trong thư mục của giao diện.',
        'This timer uses per-interface settings. Search for this name under the interface.',
      );
    }
    if (row.name.startsWith('/proc/sys/net/') && row.name.contains('/neigh/')) {
      if (row.detail == 'interval_probe_time_ms' &&
          !row.name.contains('/neigh/default/')) {
        return l(
          'Kernel này dùng bộ hẹn giờ chung trong neigh/default/interval_probe_time_ms của cùng phiên bản IP. Giá trị riêng của giao diện không đổi lịch kiểm tra.',
          'Managed probe scheduling uses neigh/default/interval_probe_time_ms for this IP version. This interface value has no scheduling effect.',
        );
      }
      if (row.detail == 'anycast_delay') {
        return l(
          'Kernel này lưu giá trị nhưng không dùng nó để hẹn giờ. Với phản hồi anycast IPv6, xem proxy_delay trên cùng giao diện.',
          'The kernel stores this value without using it as a timer. For IPv6 anycast replies, check proxy_delay on the same interface.',
        );
      }
    }
    if (row.detail == 'events_poll_msecs') {
      return l(
        'Ổ phải hỗ trợ kiểm tra sự kiện. Giá trị −1 có thể là mặc định hoặc ổ không hỗ trợ.',
        'Media event support is required. A value of −1 may indicate the default or an unsupported disk.',
      );
    }
    if (row.metadataGroup == MetadataGroup.block) {
      switch (row.detail) {
        case 'nr_requests':
          return l(
            'Nhiều ổ SCSI có thể dùng chung tài nguyên hàng đợi. Đổi độ sâu trên một ổ có thể giới hạn cả ổ khác.',
            'SCSI disks can share queue resources. Resizing one queue can limit other disks on the same host.',
          );
        case 'write_cache':
          return l(
            'Thay đổi cách kernel xử lý bộ đệm có thể khiến dữ liệu chưa được ghi xuống ổ khi mất điện.',
            'Changing the kernel cache policy can leave data unwritten during a power loss.',
          );
        case 'max_sectors_kb':
          return l(
            'Số KiB được làm tròn xuống. Ghi lại số cũ có thể đổi giới hạn ẩn của driver.',
            'The displayed KiB count rounds down. Writing it back can change a hidden driver limit.',
          );
        case 'discard_max_bytes':
          return l(
            'Có thể đọc giới hạn lớn hơn mức ghi tối đa 4.294.967.295 byte. Driver còn yêu cầu căn chỉnh theo từng ổ.',
            'Readback may exceed the write limit of 4,294,967,295 bytes. Alignment also varies by disk.',
          );
        case 'add_random':
          return l(
            'Bản mayfly tham chiếu dùng LRNG. Cờ này có thể đổi nhưng hàm nhận dữ liệu ngẫu nhiên từ ổ đĩa không thực hiện thao tác nào.',
            'The reference Mayfly kernel uses LRNG. This flag can change, but the disk randomness hook does nothing on that build.',
          );
        case 'wbt_lat_usec':
          return l(
            'Nếu WBT chưa khởi tạo, lần đọc đầu có thể lỗi và lần ghi đầu sẽ khởi tạo bộ điều tiết ghi.',
            'An uninitialized WBT can reject reads. A first write may initialize writeback throttling.',
          );
        case 'slice_idle':
          return l(
            'Tìm slice_idle_us trên cùng ổ để chỉnh thời gian chờ BFQ theo micro giây.',
            'Use slice_idle_us on this disk for the BFQ idle time in microseconds.',
          );
      }
    }
    if (row.metadataGroup == MetadataGroup.block &&
        const {'io_poll', 'io_poll_delay'}.contains(row.detail)) {
      return l(
        'Kernel tham chiếu bỏ qua hoặc từ chối ghi thuộc tính này.',
        'The reference kernel ignores or rejects writes to this attribute.',
      );
    }
    if (row.name == '/sys/fs/f2fs/tuning/reclaim_caches_kb') {
      return l(
        'Ghi vào đây chạy lệnh thu hồi bộ nhớ đệm F2FS một lần. Khi đọc, kernel trả về số tệp, nên không thể dùng giá trị này để hoàn tác.',
        'Writing here triggers a one-time F2FS cache reclaim. Reading returns a file count, so that value cannot undo the command.',
      );
    }
    return switch (row.metadataGroup) {
      MetadataGroup.binding => l(
        'Thuộc tính này thay đổi cách hệ thống chọn driver cho thiết bị. Chọn sai có thể khiến thiết bị ngừng hoạt động.',
        'This changes which driver can bind to the device. An incompatible choice can prevent it from working.',
      ),
      MetadataGroup.thermal => l(
        'Thuộc tính thuộc hệ thống quản lý nhiệt. Driver và dịch vụ của ROM có thể cùng quản lý mục này.',
        'This belongs to thermal management. The driver and ROM services may manage this entry together.',
      ),
      MetadataGroup.adaptive => l(
        'BQL tự cập nhật giới hạn này khi hoàn tất truyền. Để đặt khoảng điều chỉnh, xem limit_min và limit_max của cùng hàng đợi.',
        'BQL updates this limit on transmit completion. See limit_min and limit_max on this queue to adjust its range.',
      ),
      MetadataGroup.tx when row.detail == 'tx_maxrate' => l(
        'Giới hạn tốc độ cần driver hỗ trợ. Sự xuất hiện của tệp chưa xác nhận khả năng này.',
        'Rate limiting requires driver support. The file alone does not establish that capability.',
      ),
      MetadataGroup.tx => l(
        'XPS cần giao diện có nhiều hàng đợi truyền. Bản quét chưa xác nhận đủ hàng đợi hoặc thiếu thông tin giao diện.',
        'XPS requires multiple transmit queues. This scan lacks evidence of a second queue or the network interface.',
      ),
      MetadataGroup.block => l(
        'Thuộc tính của hàng đợi I/O này chưa có quy tắc kiểm tra riêng cho driver.',
        'This I/O queue attribute has no driver-specific validation rule yet.',
      ),
      MetadataGroup.filesystem => l(
        'Mục này phụ thuộc vào hệ thống tệp và tùy chọn gắn phân vùng. App chưa có quy tắc chỉnh phù hợp.',
        'This setting depends on the filesystem and its mount options. There is no matching validation rule yet.',
      ),
      MetadataGroup.network => l(
        'Tham số mạng chưa có quy tắc kiểm tra. Tác động có thể phụ thuộc vào giao diện hoặc cấu hình mạng của ROM.',
        'There is no validation rule for this network parameter. Its effect can depend on the interface or ROM configuration.',
      ),
      MetadataGroup.module => l(
        'Tham số module chưa có quy tắc kiểm tra kiểu và giới hạn giá trị.',
        'This module parameter has no verified type and range check yet.',
      ),
      _ => l(
        'Chỉ hiển thị thông tin. Chưa có quy tắc kiểm tra giá trị cho đường dẫn này.',
        'Metadata only. There is no verified value rule for this path.',
      ),
    };
  }

  Future<void> runOnce(EntryData row, SlabAction action) async {
    if (probing || c.busy) return;
    final owner = c;
    final token = revision;
    final title = action.title(owner.vi);
    final route = ModalRoute.of(context);
    bool current() => route?.isCurrent == true && revision == token;
    probing = true;
    try {
      await owner.slabAction(row.name, execute: false);
      if (!mounted || !current() || !owner.root) return;
      final accepted = await confirm(
        context,
        owner,
        title,
        '${row.name}\n\n${action.description(owner.vi)}\n\n${l("Chạy một lần, không thể hoàn tác. Tiếp tục?", "Run once. This cannot be undone. Continue?")}',
      );
      if (!accepted || !mounted || !current() || !owner.root) return;
      await owner.slabAction(row.name, execute: true);
      final text = owner.l(
        'Kernel đã nhận lệnh. Không có giá trị để đọc lại.',
        'Command accepted by kernel. No value is available for readback.',
      );
      if (mounted && current()) {
        await messageBox(context, title, text, close: owner.t('close'));
      } else {
        owner.feedback?.call('', '$title · $text');
      }
    } catch (e) {
      final text = problem(owner, e.toString());
      if (mounted && current()) {
        await messageBox(context, title, text, close: owner.t('close'));
      } else {
        owner.feedback?.call('', '$title · $text');
      }
    } finally {
      probing = false;
      if (mounted && token == revision && !owner.root) await load();
    }
  }

  Future<void> inspect(EntryData row) async {
    final r = row.rule;
    final action = row.action;
    if (device && selected == Dataset.sys && c.root && action != null) {
      await runOnce(row, action);
      return;
    }
    if (device && c.root && row.hasEditor && r == null) {
      final target = editorFor(row.controlPath);
      if (target != null) {
        Navigator.pop(context, target);
        return;
      }
    }
    if (!device || r == null || !c.root || !row.readable) {
      final details = [
        row.displayPath,
        if (!selected.paths && row.detail.isNotEmpty) row.detail,
        row.tag,
        if (r != null) ...[
          if (r.path == zramImmediate) zramHint(c.vi),
          if (gameHelp(r.path, c.vi) case final String text) text,
          if (r.path == inputBoostPath)
            l(
              'Chọn xung do từng cụm CPU hỗ trợ.',
              'Choose frequencies supported by each CPU policy.',
            )
          else if (r.mask)
            r.rxQueues
                ? l('Chọn hàng đợi nhận', 'Select receive queues')
                : l('Chọn CPU đang hoạt động', 'Select online CPUs')
          else
            '${r.spec} ${r.unit}'.trim(),
          r.source,
        ],
        if (action != null) action.description(c.vi),
        if (selected.paths && row.metadataGroup != null)
          row.metadataGroup!.title(c.vi),
        if (selected.paths &&
            selected != Dataset.controls &&
            !row.hasEditor &&
            action == null)
          metadataReason(row),
        if (selected == Dataset.qemu && editorFor(row.controlPath) != null)
          l(
            'Trang điều chỉnh trên máy thật · ${groupName(editorFor(row.controlPath)!)}',
            'Device editor · ${groupName(editorFor(row.controlPath)!)}',
          ),
        if (selected == Dataset.qemu && action != null)
          l(
            'Ảnh chụp QEMU chỉ để đọc. Trên thiết bị DoraCore đã kết nối root, mở /sys → Lệnh SLUB.',
            'Read-only QEMU snapshot. Connect root on DoraCore and open /sys → SLUB actions.',
          )
        else if (selected == Dataset.qemu)
          l(
            'Ảnh chụp QEMU chỉ để đọc. Các mục có quy tắc nằm trong Tinh chỉnh trên thiết bị DoraCore.',
            'Read-only QEMU snapshot. Registered controls appear under Controls on a DoraCore device.',
          )
        else if (selected == Dataset.controls && !device)
          l(
            'Kết nối root rồi quét lại để kiểm tra hỗ trợ.',
            'Connect root and rescan to verify support.',
          ),
      ];
      await messageBox(
        context,
        r?.name(c.vi) ?? action?.title(c.vi) ?? selected.label(c.vi),
        details.join('\n\n'),
        close: c.t('close'),
      );
      return;
    }
    final rescan = await showModalBottomSheet<bool>(
      context: context,
      isScrollControlled: true,
      useSafeArea: true,
      builder: (ctx) => _NodeSheet(c, row, () {
        if (mounted && selected.live && c.root) load();
      }),
    );
    if (mounted && (!c.root || rescan == true)) load();
  }
}

String problem(Console c, String code) {
  final l = c.l;
  return switch (code.toLowerCase()) {
    'unavailable' => l(
      'Không thể đọc mục này trên thiết bị.',
      'Unavailable on this device.',
    ),
    'debug_disabled' => l(
      'Cache này chưa bật gỡ lỗi SLUB. Không thực hiện kiểm tra.',
      'SLUB debugging is off for this cache. Validation was not run.',
    ),
    'wake_guard' => l(
      'Giữ nguồn đánh thức cho phím và báo thức.',
      'Keep wakeup available for keys and alarms.',
    ),
    'fs_locked' => l(
      'Tùy chọn gắn phân vùng chưa cho phép thay đổi mục này. Hãy đọc lại.',
      'This mount does not support the requested change. Reload to check its options.',
    ),
    'fs_unverified' => l(
      'Đã gửi giá trị nhưng chưa xác minh được phân vùng hoặc kết quả. Hãy quét lại.',
      'The value was sent but the volume or result could not be verified. Rescan before making further changes.',
    ),
    'ordered_queue' => l(
      'Hàng đợi này có thể yêu cầu xử lý tuần tự hoặc theo từng CPU. Chỉ có thể xem.',
      'This queue may require ordered or per-CPU processing. Read only.',
    ),
    'bfq_idle' => l(
      'Đặt slice_idle_us của ổ này từ 8.000 µs trước khi bật bảo đảm BFQ.',
      'Set this disk’s slice_idle_us to at least 8,000 µs before enabling strict BFQ guarantees.',
    ),
    'scheduler' => l(
      'Chỉ chỉnh độ sâu hàng đợi khi bộ lập lịch I/O là none.',
      'Queue depth requires the none I/O scheduler.',
    ),
    'busy' => l(
      'Đợi yêu cầu đang chạy rồi thử lại.',
      'Wait for the current request to finish.',
    ),
    'write' => l(
      'Driver từ chối ghi. Kiểm tra lại giá trị.',
      'The driver rejected this write. Read the current value again.',
    ),
    'bounds' => l(
      'Giới hạn dưới không được vượt giới hạn trên của cùng hàng đợi.',
      'The minimum must not exceed this queue’s maximum.',
    ),
    'mask_changed' => l(
      'CPU hoặc hàng đợi đã thay đổi hay vượt phạm vi 0–31. Đọc lại trước khi chỉnh.',
      'CPUs or queues changed or exceed IDs 0–31. Reload before editing.',
    ),
    'cluster_bounds' => l(
      'Kiểm tra số mức của cụm. Ở mỗi mức, ngưỡng rảnh phải nhỏ hơn hoặc bằng ngưỡng bận.',
      'Check the cluster width. Each idle threshold must be at or below its busy threshold.',
    ),
    'cluster_size' => l(
      'Kiểm tra số nhân trong cụm. Ngưỡng phải lớn hơn hoặc bằng số nhân.',
      'Check the cluster size. The threshold must be at least the number of CPUs.',
    ),
    'boost_policy' => l(
      'Không xác minh được bảng xung của 8 CPU. Đọc lại trước khi chọn mức mới.',
      'Unable to verify the frequency tables for all eight CPUs. Reload before selecting a level.',
    ),
    'conf_unverified' => l(
      'Giá trị mới có thể đã được áp dụng. Không xác minh được cấu hình sau khi ghi. Hãy quét lại trước khi chỉnh tiếp.',
      'The change may have applied. Verification failed after writing. Rescan before editing again.',
    ),
    'changed_target' => l(
      'Thiết bị đã thay đổi. Quét lại rồi chọn đúng thiết bị.',
      'Device changed. Rescan and select the device again.',
    ),
    'stale' => l(
      'Giá trị đã thay đổi. Đọc lại trước khi chỉnh.',
      'Value changed. Reload before editing.',
    ),
    'kernel' || 'not_doracore' => l(
      'Cần kernel DoraCore tương thích.',
      'DoraCore kernel required.',
    ),
    'root' => l('Cần kết nối root.', 'Root access required.'),
    'timeout' => l(
      'Hết thời gian chờ. Hãy kiểm tra lại.',
      'Request timed out. Check again.',
    ),
    'verify' || 'verify_failed' => l(
      'Chưa xác minh được giá trị sau khi ghi. Hãy đọc lại.',
      'Could not verify the write. Read the value again.',
    ),
    'invalid' => l(
      'Giá trị ngoài giới hạn hỗ trợ.',
      'Value outside supported limits.',
    ),
    _ => l(
      'Thao tác chưa hoàn tất ($code).',
      'Request did not complete ($code).',
    ),
  };
}

class _NodeSheet extends StatefulWidget {
  const _NodeSheet(this.c, this.row, this.reload);
  final VoidCallback reload;
  final Console c;
  final EntryData row;
  @override
  State<_NodeSheet> createState() => _NodeState();
}

class _NodeState extends State<_NodeSheet> {
  final input = TextEditingController();
  ControlRule get rule => widget.row.rule!;
  Console get c => widget.c;
  String l(String vi, String en) => c.l(vi, en);
  NodeReading? reading;
  String? get before => reading?.value;
  NetworkSetting get network => NetworkSetting(widget.row.controlPath, c.vi);
  String display(String value) {
    if (rule.mask) return '0x$value';
    if (rule.path == zramImmediate && rule.accepts(value)) {
      return zramValue(value, c.vi);
    }
    if (rule.group == 'game' && !rule.vector && rule.accepts(value)) {
      return gameValue(rule.path, value, c.vi);
    }
    if (network.scoped && network.hasLabels && rule.accepts(value)) {
      return network.label(value);
    }
    return value;
  }

  bool get scheduler => rule.path.endsWith('/queue/scheduler');
  bool get depthLocked =>
      rule.path.endsWith('/queue/nr_requests') && reading?.active != 'none';
  bool acceptsOriginal(String value) => rule.workMask
      ? rule.accepts(value) &&
            reading?.orderedQueue != true &&
            reading?.allows('0') == true &&
            reading?.globalMask != null
      : accepts(value);
  bool get f2fs => rule.f2fs;
  String get unit => !c.vi
      ? rule.unit
      : switch (rule.unit) {
          'blocks' => 'khối',
          'pages' => 'trang',
          _ => rule.unit,
        };
  bool accepts(String value) =>
      rule.accepts(value) &&
      (!f2fs || (reading?.fsState == 'ready' && reading?.pin != null)) &&
      (!rule.mask || reading?.allows(value) == true) &&
      (rule.path != inputBoostPath || reading?.supportsBoost(value) == true) &&
      (!rule.workMask || reading?.intersectsGlobal(value) == true) &&
      reading?.orderedQueue != true &&
      (!scheduler || reading?.schedulers.contains(value) == true) &&
      !depthLocked &&
      (widget.row.diskName == null || reading?.diskSeq != null);
  bool changedTarget = false;
  bool loading = true;
  String? error;
  @override
  void initState() {
    super.initState();
    WidgetsBinding.instance.addPostFrameCallback((_) {
      if (mounted && ModalRoute.of(context)?.isCurrent == true) read();
    });
  }

  @override
  void dispose() {
    input.dispose();
    super.dispose();
  }

  Future<void> read() async {
    setState(() {
      loading = true;
      error = null;
      reading = null;
    });
    final owner = c;
    try {
      await owner.whenIdle();
      if (!mounted || ModalRoute.of(context)?.isCurrent != true) return;
      final value = await owner.readNode(
        widget.row.controlPath,
        target: widget.row.target,
      );
      if (network.combined) {
        final scope = network.isDefault ? 'default' : value.ifindex;
        if (scope == null ||
            value.confAll == null ||
            !rule.accepts(value.confAll!) ||
            value.pin != 'conf=$scope:${value.confAll}') {
          throw const ExploreFailure('incomplete');
        }
      }
      if (mounted) {
        reading = value;
        input.text = rule.workMask && rule.accepts(value.value)
            ? value.onlineValue
            : value.value;
      }
    } catch (e) {
      changedTarget = e.toString() == 'changed_target';
      error = problem(owner, e.toString());
    }
    if (mounted) setState(() => loading = false);
  }

  Future<void> apply() async {
    final old = before!;
    final next = input.text.trim();
    if (old == next || !accepts(next) || !acceptsOriginal(old)) return;
    if (widget.row.protectedWake && next == 'disabled') return;
    FocusScope.of(context).unfocus();
    final note = rule.path == '/sys/kernel/mm/uksm/cpu_governor'
        ? l(
            'Chế độ này đặt lại cả giới hạn CPU và thời gian quét UKSM.',
            'This preset also resets UKSM CPU limits and scan timings.',
          )
        : rule.path.endsWith('_unmute_delay')
        ? l(
            'Áp dụng khi mở mic. Độ trễ lớn có thể làm mất phần đầu câu nói. Driver có thể tự tăng độ trễ khi dùng mic analog.',
            'Applies at microphone startup. Longer delays may cut off the start of speech. The driver may raise this delay for analog microphones.',
          )
        : rule.path.contains('/spi4.0/grip_')
        ? l(
            'Giữ màn hình sáng. App đọc lại bộ nhớ đệm của driver, nên hãy kiểm tra cảm ứng ở mép sau khi áp dụng.',
            'Keep the screen awake. Readback uses the driver cache. Test edge touches after applying.',
          )
        : rule.path.contains('_ratelimit_') &&
              rule.path.startsWith('/sys/fs/ext4/')
        ? l(
            'Đổi giới hạn có thể làm mất thông báo chẩn đoán hoặc tạo quá nhiều nhật ký. Thiết lập chỉ áp dụng cho phân vùng này.',
            'This limit can hide diagnostics or flood the log. Only this volume is affected.',
          )
        : rule.workMask
        ? l(
            'Áp dụng cho hàng đợi này. Công việc đang chạy có thể tiếp tục trên CPU cũ. Chọn quá ít CPU có thể làm tăng độ trễ.',
            'Applies to this workqueue. Running work may stay on the old CPUs. Choosing too few CPUs can increase latency.',
          )
        : rule.audioDelay
        ? l(
            'Độ trễ ngắn có thể gây tiếng bật khi chuyển bài. Một số driver âm thanh có thể bỏ qua thiết lập này.',
            'Short delays may cause clicks between tracks. Some audio drivers ignore this setting.',
          )
        : rule.wakeup
        ? l(
            'Tắt có thể làm mất sự kiện đánh thức hoặc chậm thông báo. Bật có thể làm máy thức thường xuyên hơn.',
            'Disabling can prevent wake events or delay notifications. Enabling may wake the device more often.',
          )
        : rule.path.startsWith('/sys/power/pm_') &&
              !rule.path.endsWith('/pm_async')
        ? l(
            'Nhật ký chi tiết có thể làm tăng chi phí khi ngủ và thức.',
            'Detailed logging may add overhead during suspend and resume.',
          )
        : rule.mask
        ? l(
            'Thay đổi cách phân tải mạng có thể ảnh hưởng độ trễ và mức tiêu thụ pin. Kernel có thể loại CPU không khả dụng.',
            'Changing network steering can affect latency and battery life. The kernel may exclude unavailable CPUs.',
          )
        : rule.path.endsWith('/rps_flow_cnt') ||
              rule.path.endsWith('/rps_sock_flow_entries')
        ? l(
            'Đổi kích thước sẽ xóa các ánh xạ luồng đã học. Khôi phục kích thước không khôi phục các ánh xạ này.',
            'Resizing clears learned flow mappings. Restoring the size does not restore those mappings.',
          )
        : rule.path.startsWith('/sys/fs/ext4/') &&
              !rule.path.endsWith('/inode_readahead_blks')
        ? l(
            'Các mục cấp phát này có thể không ảnh hưởng tới phân vùng chỉ đọc. Thay đổi chính sách không hoàn tác dữ liệu đã ghi.',
            'Allocation settings may have no effect on a read-only mount. Restoring a policy cannot reverse past writes.',
          )
        : rule.path.contains('/byte_queue_limits/')
        ? l(
            'Chỉ tác động nếu driver sử dụng BQL. Thay đổi giới hạn có thể ảnh hưởng tới độ trễ và tốc độ truyền.',
            'Only effective on drivers using BQL. Limits can affect transmission latency and throughput.',
          )
        : rule.path.endsWith('/sleep_disabled') ||
              rule.path.endsWith('/cpuidle/state1/disable')
        ? l(
            'Tắt trạng thái nghỉ sâu có thể làm tăng mức tiêu thụ pin.',
            'Disabling deeper idle can increase battery drain.',
          )
        : rule.path.startsWith('/sys/devices/virtual/workqueue/')
        ? l(
            'Chỉ áp dụng cho hàng đợi đã chọn. Giới hạn quá thấp có thể làm chậm công việc nền.',
            'Only the selected queue changes. Low limits can delay background work.',
          )
        : rule.path.contains('/iosched/lat_target_')
        ? l(
            'Đổi thời hạn sẽ đặt lại mô hình độ trễ của loại I/O này. Khôi phục số cũ không phục hồi dữ liệu đã học.',
            'Changing the deadline resets the latency model for this operation. Restoring the number does not recover learned data.',
          )
        : rule.path.endsWith('/events_dfl_poll_msecs')
        ? l(
            'Chỉ áp dụng cho ổ dùng bộ hẹn giờ mặc định. Chu kỳ ngắn có thể làm tăng mức tiêu thụ pin.',
            'Applies only to disks using default event polling. Short intervals may increase power use.',
          )
        : rule.path.endsWith('/queue/nr_requests')
        ? l(
            'Thay đổi độ sâu có thể tạm dừng I/O. Driver có thể từ chối mức vượt khả năng của thiết bị.',
            'Resizing may stall I/O. The driver may reject a value outside device capacity.',
          )
        : rule.path.endsWith('/queue/scheduler')
        ? l(
            'Chỉ đổi ổ đang chọn. Việc đổi bộ lập lịch có thể đặt lại tham số I/O của ổ.',
            'Only this disk changes. Switching schedulers may reset its I/O settings.',
          )
        : rule.path.startsWith('/proc/sys/kernel/sched_util_clamp_')
        ? l(
            'Giới hạn min phải nhỏ hơn hoặc bằng max. Khôi phục giá trị không tắt cơ chế theo dõi UCLAMP đã kích hoạt.',
            'The min cap must not exceed max. Restoring the numbers leaves UCLAMP accounting enabled.',
          )
        : rule.path.startsWith('/proc/sys/kernel/sched_deadline_period_')
        ? l(
            'Thu hẹp khoảng chu kỳ có thể khiến yêu cầu SCHED_DEADLINE mới thất bại.',
            'A narrower range can cause new SCHED_DEADLINE requests to fail.',
          )
        : rule.path.endsWith('/laptop_mode')
        ? l(
            'Trì hoãn ghi dữ liệu có thể làm mất nhiều dữ liệu hơn khi mất nguồn.',
            'Delaying writes may increase data loss if power is interrupted.',
          )
        : rule.path.endsWith('/max_map_count')
        ? l(
            'Giảm giới hạn có thể khiến ứng dụng lớn không cấp phát được vùng nhớ mới.',
            'Lower limits can prevent large apps from creating new memory mappings.',
          )
        : widget.row.name.contains('/ipv6/conf/default/')
        ? l(
            'Mặc định này áp dụng khi khởi tạo giao diện IPv6 mới.',
            'This default applies to newly created IPv6 interfaces.',
          )
        : widget.row.name.contains('/neigh/') ||
              widget.row.name.contains('/ipv4/conf/')
        ? widget.row.name.contains('/default/')
              ? l(
                  'Giá trị mặc định có thể áp dụng cho nhiều giao diện mạng.',
                  'Defaults can affect multiple network interfaces.',
                )
              : l(
                  'Giao diện có thể ngừng kế thừa giá trị mặc định cho đến khi được tạo lại, kể cả khi bạn đặt lại số cũ.',
                  'This interface may stop inheriting defaults until it is recreated, even after restoring the previous number.',
                )
        : rule.path.endsWith('/power/autosuspend_delay_ms')
        ? l(
            'Giá trị −1 ngăn thiết bị tự ngủ và có thể tăng mức tiêu thụ pin.',
            'A value of −1 prevents autosuspend and can increase battery usage.',
          )
        : rule.path.contains('/power/')
        ? l(
            'Cài đặt này có thể làm thay đổi mức tiêu thụ pin hoặc cách thiết bị ngủ.',
            'This can affect battery use or device suspend.',
          )
        : '';
    final guidance = [
      if (rule.path == zramImmediate) zramHint(c.vi),
      if (f2fsHelp(rule.path, c.vi, reading?.pin) case final String hint) hint,
      if (network.combined)
        'conf/all · ${network.label(reading!.confAll!)}. ${network.policy(reading!.confAll!)}',
      if (network.help case final String text) text,
      if (gameHelp(rule.path, c.vi) case final String gameNote) gameNote,
      if (note.isNotEmpty) note,
    ].join('\n\n');
    final accepted = await confirm(
      context,
      c,
      rule.name(c.vi),
      '${widget.row.displayPath}\n\n${display(old)} → ${display(next)} $unit\n\n$guidance ${l("Áp dụng ngay cho phiên này. Không lưu khi khởi động.", "Apply now for this session only. Not restored on boot.")}',
    );
    if (!mounted || !accepted || ModalRoute.of(context)?.isCurrent != true) {
      return;
    }
    final owner = c;
    final route = ModalRoute.of(context)!;
    final name = rule.name(c.vi);
    final appliedUnit = unit;
    final refresh = scheduler || rule.path == frameTrackingPath
        ? widget.reload
        : null;
    final diskPath = widget.row.preciseRatio ?? widget.row.name;
    final formatHex = rule.mask;
    setState(() => loading = true);
    try {
      final value = await owner.changeNode(
        widget.row.controlPath,
        next,
        old,
        target:
            reading!.pin ??
            (reading!.diskSeq != null
                ? 'diskseq=${reading!.diskSeq}:$diskPath'
                : reading!.ifindex == null
                ? widget.row.target
                : 'ifindex=${reading!.ifindex}'),
      );
      owner.feedback?.call(
        '',
        '$name · ${formatHex ? '0x' : ''}$value $appliedUnit',
      );
      if (mounted && route.isCurrent) Navigator.pop(context);
    } catch (e) {
      final message = problem(owner, e.toString());
      if (!mounted || !route.isCurrent) {
        owner.feedback?.call('', '$name · $message');
        return;
      }
      setState(() {
        reading = null;
        loading = false;
        changedTarget = const {
          'changed_target',
          'conf_unverified',
          'fs_unverified',
        }.contains(e.toString());
        error = message;
      });
    } finally {
      refresh?.call();
    }
  }

  @override
  Widget build(BuildContext context) {
    final editable =
        before != null && acceptsOriginal(before!) && widget.row.writable;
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
            Text(rule.name(c.vi), style: strong(22)),
            const SizedBox(height: 10),
            SelectableText(
              widget.row.displayPath,
              style: TextStyle(color: context.dim),
            ),
            Note(rule.source),
            if (loading)
              const LinearProgressIndicator()
            else if (error != null) ...[
              Note(error!),
              OutlinedButton(
                onPressed: changedTarget
                    ? () => Navigator.pop(context, true)
                    : read,
                child: Text(
                  changedTarget
                      ? l('Quét lại', 'Rescan')
                      : l('Đọc lại', 'Reload'),
                ),
              ),
            ] else ...[
              Text(
                '${l("Hiện tại", "Current")}  ·  ${display(before!)} $unit',
                style: strong(18, color: context.accent),
              ),
              const SizedBox(height: 14),
              if (f2fs)
                F2fsCard(
                  path: widget.row.controlPath,
                  editable: editable,
                  reading: reading!,
                  vi: c.vi,
                ),
              if (editable)
                if (f2fsHelp(rule.path, c.vi, reading?.pin)
                    case final String hint)
                  Note(hint),
              if (rule.path == zramImmediate) Note(zramHint(c.vi)),
              if (gameHelp(rule.path, c.vi) case final String gameNote)
                Note(gameNote),
              if (network.combined)
                NetworkPolicyCard(
                  setting: network,
                  all: reading!.confAll!,
                  selection: input.text,
                ),
              if (network.help case final String text) Note(text),
              if (widget.row.neighborPeer != null) ...[
                if (widget.row.name.contains('/neigh/default/'))
                  Note(
                    l(
                      'Giá trị mặc định áp dụng cho các giao diện đang kế thừa nó.',
                      'This default affects interfaces that inherit it.',
                    ),
                  ),
                Note(
                  widget.row.detail == 'unres_qlen'
                      ? l(
                          'Chỉnh giới hạn theo byte. Số gói chỉ là ước tính. Giảm giới hạn có thể làm mất gói đang chờ.',
                          'Edit the limit in bytes. The packet count is approximate. Lower limits can drop queued packets.',
                        )
                      : l(
                          'Dùng mili giây để tránh làm tròn bộ hẹn giờ cũ.',
                          'Use milliseconds to avoid rounding the legacy timer.',
                        ),
                ),
              ],
              if (widget.row.preciseRatio != null)
                Note(
                  l(
                    'Bạn đang chỉnh tỷ lệ chính xác trên cùng thiết bị. 10.000 ppm bằng 1%. Số byte thay đổi theo bộ nhớ hiện có.',
                    'Editing the exact ratio for this device. 10,000 ppm equals 1%. The byte count varies with available memory.',
                  ),
                ),
              if (rule.wakeup)
                Note(
                  reading!.wakeCount == null
                      ? l(
                          'Không có số đếm trong lúc kiểm tra trước khi ngủ.',
                          'Suspend-check count unavailable.',
                        )
                      : '${l("Sự kiện khi kiểm tra trước khi ngủ", "Events during suspend checks")} · ${reading!.wakeCount}',
                ),
              if (rule.workMask &&
                  rule.accepts(before!) &&
                  reading!.allows('0') &&
                  before != reading!.onlineValue)
                Note(
                  l(
                    'Yêu cầu cũ có CPU ngoại tuyến. Chỉ CPU đang hoạt động được giữ khi áp dụng.',
                    'The old request includes offline CPUs. Applying keeps only online CPUs.',
                  ),
                ),
              if (rule.workMask && !reading!.intersectsGlobal(before!))
                Note(
                  l(
                    'Mặt nạ cũ không giao với giới hạn chung nên kernel dùng giới hạn chung.',
                    'The current request has no overlap. The kernel falls back to the global limit.',
                  ),
                ),
              if (rule.audioDelay)
                Note(
                  l(
                    'Đặt 0 để tắt nguồn ngay khi ngừng phát. Không ảnh hưởng khi ghi âm.',
                    'Set 0 for immediate power-down after playback. Recording is unaffected.',
                  ),
                ),
              if (reading?.orderedQueue == true)
                Note(problem(c, 'ordered_queue'))
              else if (widget.row.protectedWake && before == 'enabled')
                Note(problem(c, 'wake_guard'))
              else if (depthLocked)
                Note('${reading?.active ?? ""} · ${problem(c, "scheduler")}')
              else if (!editable && !f2fs)
                Note(
                  l(
                    'Giá trị hoặc quyền ghi chưa phù hợp để chỉnh.',
                    'Read-only mode or unsupported current value.',
                  ),
                )
              else if (editable) ...[
                if (rule.path.contains('/core_ctl/busy_'))
                  Note(
                    l(
                      'Mỗi mức ứng với số nhân đang hoạt động trong cụm. Ngưỡng rảnh không được vượt ngưỡng bận.',
                      'Each level corresponds to the number of active cores. Idle thresholds cannot exceed busy thresholds.',
                    ),
                  ),
                if (rule.path.endsWith('/core_ctl/task_thres'))
                  Note(
                    l(
                      'WALT yêu cầu toàn bộ nhân của cụm khi đạt ngưỡng. Giá trị 4294967295 tắt ngưỡng này.',
                      'WALT requests the whole cluster at this threshold. Use 4294967295 to disable this trigger.',
                    ),
                  ),
                if (rule.path.contains('/byte_queue_limits/'))
                  Note(
                    l(
                      'BQL chỉ có tác dụng nếu driver cập nhật số byte đang truyền.',
                      'BQL requires transmit accounting by the driver.',
                    ),
                  ),
                if (rule.path.endsWith('/sync_decompress'))
                  Note(
                    l(
                      '0 tự động · 1 đồng bộ cả lượt đọc nhỏ · 2 tắt giải nén đồng bộ. Kernel có thể tự chuyển 0 sang 1.',
                      '0 automatic · 1 include small reads · 2 disable synchronous decompression. The kernel can switch 0 to 1.',
                    ),
                  ),
                if (rule.path.contains('_ratelimit_interval_ms') &&
                    rule.path.startsWith('/sys/fs/ext4/'))
                  Note(
                    l(
                      'Kernel này dùng jiffies dù tên tệp có _ms. Với HZ=250, 1.250 jiffies bằng 5 giây.',
                      'This kernel uses jiffies despite the _ms suffix. At HZ=250, 1,250 jiffies equal 5 seconds.',
                    ),
                  ),
                if (rule.path.endsWith('/app_solicit'))
                  Note(
                    l(
                      'Nếu không có dịch vụ phân giải đang lắng nghe, tăng số lần hỏi có thể làm chậm kết nối.',
                      'Extra probes can delay connections when no userspace resolver is listening.',
                    ),
                  ),
                if (rule.unit == 'cs')
                  Note(l('1 cs bằng 10 ms.', '1 cs equals 10 ms.')),
                if (rule.path.endsWith('/rps_flow_cnt') ||
                    rule.path.endsWith('/rps_sock_flow_entries'))
                  Note(
                    l(
                      'RFS cần cả bảng toàn hệ thống và bảng của hàng đợi nhận. Đặt 0 để tắt bảng này.',
                      'RFS needs both the system table and the receive queue table. Set 0 to disable this table.',
                    ),
                  ),
                if (rule.wakeup)
                  _WakeChoices(
                    vi: c.vi,
                    value: input.text,
                    onChanged: (text) => setState(() => input.text = text),
                  )
                else if (scheduler)
                  _SchedulerChoices(
                    rule: rule,
                    reading: reading!,
                    vi: c.vi,
                    selected: input.text,
                    onChanged: (text) => setState(() => input.text = text),
                  )
                else if (rule.mask)
                  _MaskFields(
                    rule: rule,
                    vi: c.vi,
                    choices: reading!.choices,
                    globalMask: reading!.globalMask,
                    value: input.text,
                    onChanged: (text) => setState(() => input.text = text),
                  )
                else if (rule.path == inputBoostPath)
                  TouchBoostFields(
                    vi: c.vi,
                    policies: reading!.policies,
                    value: input.text,
                    onChanged: (text) => setState(() => input.text = text),
                  )
                else if (rule.vector)
                  _VectorFields(
                    rule: rule,
                    original: before!,
                    vi: c.vi,
                    onChanged: (value) => setState(() => input.text = value),
                  )
                else if (rule.numeric)
                  TextField(
                    controller: input,
                    onChanged: (_) => setState(() {}),
                    keyboardType: const TextInputType.numberWithOptions(
                      signed: true,
                    ),
                    decoration: InputDecoration(
                      border: const OutlineInputBorder(),
                      labelText: l('Giá trị mới', 'New value'),
                      helperText: '${rule.spec.replaceAll(":", " … ")} $unit',
                    ),
                  )
                else
                  Wrap(
                    spacing: 8,
                    children: [
                      for (final v in rule.spec.split('|'))
                        ChoiceChip(
                          label: Text(display(v)),
                          selected: input.text == v,
                          onSelected: (_) => setState(() => input.text = v),
                        ),
                    ],
                  ),
                const SizedBox(height: 12),
                FilledButton(
                  onPressed:
                      input.text.trim() != before && accepts(input.text.trim())
                      ? apply
                      : null,
                  child: Text(c.t('apply')),
                ),
              ],
            ],
          ],
        ),
      ),
    );
  }
}

class _VectorFields extends StatefulWidget {
  const _VectorFields({
    required this.rule,
    required this.original,
    required this.vi,
    required this.onChanged,
  });
  final ControlRule rule;
  final String original;
  final bool vi;
  final ValueChanged<String> onChanged;
  @override
  State<_VectorFields> createState() => _VectorFieldsState();
}

class _VectorFieldsState extends State<_VectorFields> {
  late final values = widget.original.split(' ');
  @override
  Widget build(BuildContext context) {
    final rule = widget.rule;
    final fields = rule.fields;
    final vi = widget.vi;
    String label(int i) {
      if (rule.ordered) {
        return (vi
            ? ['Tối thiểu', 'Mặc định', 'Tối đa']
            : ['Minimum', 'Default', 'Maximum'])[i];
      }
      if (rule.path.contains('/core_ctl/busy_')) {
        return vi ? '${i + 1} nhân hoạt động' : 'Active cores · ${i + 1}';
      }
      if (rule.path.endsWith('/load_sync_settings')) {
        return (vi
            ? [
                'Ngưỡng tải',
                'Bằng hoặc dưới ngưỡng (%)',
                'Tỷ lệ trên ngưỡng (%)',
              ]
            : ['Load threshold', 'At or below (%)', 'Above (%)'])[i];
      }
      if (rule.path.endsWith('/sched_lrpb_active_ms')) {
        return '${vi ? "Cửa sổ" : "Window"} ${['≤8', '12', '≥16'][i]} ms';
      }
      if (rule.path.endsWith('_clust')) return vi ? 'Cụm $i' : 'Cluster $i';
      if (fields.length == 8) return 'CPU $i';
      if (rule.path.endsWith('/sched_pipeline_rearrange_delay_ms')) {
        return (vi
            ? ['Chu kỳ (ms)', 'Số cửa sổ bỏ qua']
            : ['Interval (ms)', 'Skipped windows'])[i];
      }
      if (fields.length == 2) {
        return vi ? 'Cụm $i ↔ ${i + 1}' : 'Cluster $i ↔ ${i + 1}';
      }
      return vi ? 'Cấp ${i + 1}' : 'Level ${i + 1}';
    }

    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        if (rule.path.endsWith('/load_sync_settings'))
          Note(
            vi
                ? 'Chỉ có tác dụng khi đồng bộ tải đang hoạt động và cửa sổ WALT ngắn hơn 16 ms. Từ 16 ms, kernel dùng bảng 60 FPS riêng.'
                : 'Applies only when load sync is active and the WALT window is shorter than 16 ms. At 16 ms or longer the kernel uses a separate 60 FPS table.',
          ),
        if (rule.path.endsWith('/sched_lrpb_active_ms'))
          Note(
            vi
                ? 'Đặt 0 để tắt tăng tốc cho nhóm cửa sổ tương ứng. Mức cuối áp dụng cho mọi cửa sổ từ 16 ms trở lên.'
                : 'Set 0 to disable boosting for that window group. The last field applies to all windows of 16 ms or longer.',
          ),
        if (rule.ordered)
          Note(
            vi
                ? 'Nhập ba mức theo thứ tự tăng dần hoặc bằng nhau.'
                : 'Enter three sizes in nondecreasing order.',
          ),
        if (fields.first == 'ratio')
          Note(
            vi
                ? 'Đơn vị 0,01% CPU. MAX/n là giới hạn CPU chia cho n.'
                : 'Units of 0.01% CPU. MAX/n divides the CPU budget by n.',
          ),
        for (final (i, spec) in fields.indexed)
          Padding(
            padding: const EdgeInsets.only(top: 12),
            child: TextFormField(
              key: Key('vector-$i'),
              initialValue: values[i],
              autocorrect: false,
              keyboardType: spec == 'ratio'
                  ? TextInputType.text
                  : TextInputType.number,
              decoration: InputDecoration(
                border: const OutlineInputBorder(),
                labelText: label(i),
                helperMaxLines: 3,
                helperText: spec == 'ratio'
                    ? '1 … 1000 · MAX/1, MAX/2, MAX/4, MAX/5, MAX/10'
                    : '${spec.replaceAll(":", " … ")} ${rule.unit}',
              ),
              onChanged: (v) {
                values[i] = v.trim();
                widget.onChanged(
                  values.any((v) => v.contains(RegExp(r'\s')))
                      ? ''
                      : values.join(' '),
                );
              },
            ),
          ),
      ],
    );
  }
}

class _MaskFields extends StatelessWidget {
  const _MaskFields({
    required this.rule,
    required this.vi,
    required this.choices,
    required this.globalMask,
    required this.value,
    required this.onChanged,
  });
  final ControlRule rule;
  final bool vi;
  final List<int> choices;
  final int? globalMask;
  final String value;
  final ValueChanged<String> onChanged;

  @override
  Widget build(BuildContext context) {
    final bits = int.parse(value, radix: 16);
    final rx = rule.rxQueues;
    final active = bits & (globalMask ?? 0);
    final help = rule.workMask
        ? (vi
              ? 'Chọn CPU cho hàng đợi này. Kernel còn áp dụng giới hạn CPU chung.'
              : 'Select CPUs for this workqueue. The global CPU limit also applies.')
        : rule.path.endsWith('/rps_default_mask')
        ? (vi
              ? 'Áp dụng cho hàng đợi nhận tạo sau khi thay đổi.'
              : 'Applies to receive queues created after this change.')
        : rule.path.endsWith('/rps_cpus')
        ? (vi
              ? 'Chọn CPU xử lý gói đến từ hàng đợi này.'
              : 'Choose CPUs to process packets from this receive queue.')
        : rx
        ? (vi
              ? 'Chọn hàng đợi nhận ghép với hàng đợi truyền này.'
              : 'Choose receive queues to pair with this transmit queue.')
        : (vi
              ? 'Chọn CPU có thể dùng hàng đợi truyền này.'
              : 'Choose CPUs that can use this transmit queue.');
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Note(help),
        if (rule.workMask && globalMask != null)
          Note(
            '${vi ? "Giới hạn chung" : "Global limit"} · ${choices.where((id) => globalMask! & (1 << id) != 0).map((id) => "CPU $id").join(", ")}',
          ),
        LayoutBuilder(
          builder: (context, constraints) {
            final scale = MediaQuery.textScalerOf(context).scale(14) / 14;
            final capacity = ((constraints.maxWidth + 8) / (90 * scale))
                .floor()
                .clamp(1, 4);
            final columns = capacity == 3 && choices.length == 4 ? 2 : capacity;
            final width = (constraints.maxWidth - 8 * (columns - 1)) / columns;
            return Wrap(
              spacing: 8,
              children: [
                for (final id in choices)
                  SizedBox(
                    width: width,
                    child: FilterChip(
                      key: Key('mask-$id'),
                      showCheckmark: false,
                      selected: bits & (1 << id) != 0,
                      selectedColor: context.accent,
                      labelStyle: strong(
                        14,
                        color: bits & (1 << id) != 0
                            ? context.scheme.onPrimary
                            : context.text,
                      ),
                      labelPadding: EdgeInsets.zero,
                      label: Center(child: Text('${rx ? "RX" : "CPU"} $id')),
                      onSelected: (_) =>
                          onChanged((bits ^ (1 << id)).toRadixString(16)),
                    ),
                  ),
              ],
            );
          },
        ),
        const SizedBox(height: 6),
        Text(
          rule.workMask
              ? active == 0
                    ? (vi
                          ? 'Chọn ít nhất một CPU trong giới hạn chung.'
                          : 'Select at least one CPU within the global limit.')
                    : '${vi ? "CPU trong giới hạn chung" : "CPUs within global limit"} · ${choices.where((id) => active & (1 << id) != 0).join(", ")}'
              : bits == 0
              ? (vi
                    ? 'Không chọn · Tắt ánh xạ này'
                    : 'None selected · Mapping off')
              : '${vi ? "Mặt nạ mới" : "New mask"} · 0x$value',
          style: strong(15, color: context.accent),
        ),
      ],
    );
  }
}

class _SchedulerChoices extends StatelessWidget {
  const _SchedulerChoices({
    required this.rule,
    required this.reading,
    required this.vi,
    required this.selected,
    required this.onChanged,
  });
  final ControlRule rule;
  final NodeReading reading;
  final bool vi;
  final String selected;
  final ValueChanged<String> onChanged;

  String hint(String name) => switch (name) {
    'bfq' =>
      vi
          ? 'Chia băng thông giữa các tiến trình'
          : 'Share bandwidth between processes',
    'kyber' => vi ? 'Điều chỉnh theo độ trễ mục tiêu' : 'Use latency targets',
    'adios' =>
      vi ? 'Gom lô theo mô hình độ trễ' : 'Batch I/O using a latency model',
    'mq-deadline' =>
      vi
          ? 'Đặt thời hạn cho yêu cầu đọc và ghi'
          : 'Set read and write deadlines',
    _ =>
      vi
          ? 'Chuyển trực tiếp yêu cầu cho driver'
          : 'Send requests directly to the driver',
  };

  @override
  Widget build(BuildContext context) => Column(
    crossAxisAlignment: CrossAxisAlignment.stretch,
    children: [
      for (final name in reading.schedulers.where(rule.accepts))
        Padding(
          padding: const EdgeInsets.only(bottom: 7),
          child: Semantics(
            selected: selected == name,
            button: true,
            child: Material(
              color: selected == name
                  ? context.accent.withValues(alpha: .10)
                  : context.page,
              clipBehavior: Clip.antiAlias,
              shape: RoundedRectangleBorder(
                borderRadius: BorderRadius.circular(14),
                side: BorderSide(
                  color: selected == name ? context.accent : context.line,
                ),
              ),
              child: InkWell(
                onTap: () => onChanged(name),
                child: Padding(
                  padding: const EdgeInsets.symmetric(
                    horizontal: 14,
                    vertical: 12,
                  ),
                  child: Row(
                    children: [
                      Icon(
                        selected == name
                            ? Icons.radio_button_checked
                            : Icons.radio_button_off,
                        color: selected == name ? context.accent : context.dim,
                        size: 20,
                      ),
                      const SizedBox(width: 12),
                      Expanded(
                        child: Column(
                          crossAxisAlignment: CrossAxisAlignment.start,
                          children: [
                            Text(name, style: strong(16)),
                            Text(
                              hint(name),
                              style: TextStyle(
                                color: context.dim,
                                fontSize: 13,
                              ),
                            ),
                          ],
                        ),
                      ),
                    ],
                  ),
                ),
              ),
            ),
          ),
        ),
    ],
  );
}

class _WakeChoices extends StatelessWidget {
  const _WakeChoices({
    required this.vi,
    required this.value,
    required this.onChanged,
  });
  final bool vi;
  final String value;
  final ValueChanged<String> onChanged;

  @override
  Widget build(BuildContext context) {
    final enabled = value == 'enabled';
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Note(
          vi
              ? 'Thiết bị này có thể đánh thức máy khi hệ thống đang ngủ.'
              : 'This device can wake the system from suspend.',
        ),
        Material(
          color: context.page,
          borderRadius: BorderRadius.circular(16),
          child: SwitchListTile(
            value: enabled,
            secondary: Icon(
              enabled
                  ? Icons.notifications_active_outlined
                  : Icons.notifications_off_outlined,
              color: enabled ? context.accent : context.dim,
            ),
            title: Text(
              vi ? 'Cho phép đánh thức' : 'Allow wakeup',
              style: strong(16),
            ),
            subtitle: Text(
              enabled ? (vi ? 'Bật' : 'Enabled') : (vi ? 'Tắt' : 'Disabled'),
            ),
            onChanged: (v) => onChanged(v ? 'enabled' : 'disabled'),
          ),
        ),
      ],
    );
  }
}

class _DelayPanel extends StatelessWidget {
  const _DelayPanel({
    required this.vi,
    required this.checking,
    required this.readyOnly,
    required this.ready,
    required this.checked,
    required this.total,
    required this.partial,
    required this.failure,
    required this.onCheck,
    required this.onFilter,
  });
  final bool vi, checking, readyOnly, partial;
  final int ready, checked, total;
  final String failure;
  final VoidCallback onCheck;
  final ValueChanged<bool> onFilter;

  @override
  Widget build(BuildContext context) {
    String l(String viLabel, String enLabel) => vi ? viLabel : enLabel;
    return Container(
      margin: const EdgeInsets.symmetric(vertical: 10),
      padding: const EdgeInsets.all(16),
      decoration: BoxDecoration(
        color: context.paper,
        borderRadius: BorderRadius.circular(18),
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Row(
            children: [
              Icon(Icons.bedtime_outlined, color: context.accent, size: 21),
              const SizedBox(width: 10),
              Expanded(
                child: Text(
                  l('Độ trễ tự ngủ', 'Autosuspend delay'),
                  style: strong(17),
                ),
              ),
            ],
          ),
          const SizedBox(height: 8),
          Note(
            l(
              'Đọc độ trễ của tất cả thiết bị trong /sys. Không ghi giá trị.',
              'Read delays across all devices in /sys. No values are written.',
            ),
          ),
          if (checking)
            const LinearProgressIndicator()
          else ...[
            if (failure.isNotEmpty) Note(failure),
            if (checked > 0) ...[
              Text(
                l(
                  '$ready mục có thể chỉnh · $checked/$total đã kiểm tra',
                  '$ready editable · $checked/$total checked',
                ),
                style: strong(14, color: context.accent),
              ),
              const SizedBox(height: 8),
              if (ready > 0)
                Wrap(
                  spacing: 8,
                  children: [
                    for (final only in [false, true])
                      ChoiceChip(
                        key: Key(only ? 'delay-ready' : 'delay-all'),
                        label: Text(
                          only
                              ? l('Có trình chỉnh', 'Has editor')
                              : l('Tất cả', 'All'),
                        ),
                        selected: readyOnly == only,
                        showCheckmark: false,
                        onSelected: (_) => onFilter(only),
                      ),
                  ],
                ),
            ],
            if (partial)
              Note(
                l(
                  'Kết quả chưa đầy đủ. Quét lại /sys nếu thiết bị đã thay đổi.',
                  'Partial results. Refresh /sys if the devices have changed.',
                ),
              ),
            const SizedBox(height: 5),
            FilledButton.icon(
              key: const Key('check-delays'),
              onPressed: onCheck,
              icon: const Icon(Icons.manage_search, size: 22),
              label: Text(
                checked == 0
                    ? l('Kiểm tra', 'Check')
                    : l('Kiểm tra lại', 'Check again'),
              ),
            ),
          ],
        ],
      ),
    );
  }
}
