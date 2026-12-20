// SPDX-License-Identifier: GPL-2.0-only
import 'dart:convert';
import 'dart:io';
import 'package:doracore_toolkit/kernel_index.dart';
import 'package:flutter_test/flutter_test.dart';

void main() {
  final path = Platform.environment['DORACORE_CAPTURE'];
  test(
    'compare live parser and export against an external path inventory',
    () {
      final root = Directory(path!);
      String read(String name) => File('${root.path}/$name').readAsStringSync();
      final catalog = KernelIndex.decode((
        File('assets/kernel.json').readAsStringSync(),
        File('android/app/src/main/assets/controls.tsv').readAsStringSync(),
      ));
      final summary = jsonDecode(read('summary.json'));
      final rows = <String, EntryData>{};
      for (final ds in [
        Dataset.sys,
        Dataset.sysctl,
        Dataset.proc,
        Dataset.controls,
      ]) {
        final lines = const LineSplitter().convert(read('${ds.name}.txt'));
        expect(lines.removeLast(), 'DC_STATUS=ok');
        final items = KernelIndex.parseLive((
          ds,
          lines.join('\n'),
          catalog.rules,
        ));
        expect(items.length, lines.length);
        final report = jsonDecode(
          utf8.decode(
            encodeReport((
              dataset: ds,
              revision: catalog.revision,
              device: true,
              partial: false,
              total: items.length,
              rows: items,
            )),
          ),
        );
        expect(report['exported'], items.length);
        for (final row in items) {
          rows[row.name] = row;
          if (row.alias != null) {
            expect(report['aliases'][row.name], row.alias);
          }
        }
      }
      expect(rows.length, summary['paths']);
      if (summary['metadata_groups'] != null) {
        final counts = <String, int>{};
        for (final row in rows.values) {
          final type = row.metadataGroup?.name;
          if (type != null) counts[type] = (counts[type] ?? 0) + 1;
        }
        expect(counts, summary['metadata_groups']);
      }
      final status = summary['by_status'];
      expect(
        rows.values.where((r) => r.hasEditor).length,
        status['advanced-rule'] +
            status['dedicated-editor'] +
            (status['linked-editor'] ?? 0),
      );
      expect(
        rows.values.where((r) => r.action != null).length,
        status['action-candidate'],
      );
      expect(
        rows.values
            .where((r) => r.rule != null)
            .map((r) => r.rule!.path)
            .toSet()
            .length,
        summary['matched_templates'],
      );
    },
    skip: path == null
        ? 'Set DORACORE_CAPTURE to a local metadata capture'
        : false,
  );
}
