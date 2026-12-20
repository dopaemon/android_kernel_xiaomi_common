// SPDX-License-Identifier: GPL-2.0-only
import 'package:flutter/material.dart';
import 'package:lucide_icons_flutter/lucide_icons.dart';
import 'console.dart';

const lime = Color(0xffc1ff31);
const black = Color(0xff0a0c0f);
const blue = Color(0xff5cdaff);
const amber = Color(0xffffab5e);

extension Palette on BuildContext {
  ColorScheme get scheme => Theme.of(this).colorScheme;
  bool get dark => scheme.brightness == Brightness.dark;
  Color get accent => scheme.primary;
  Color get text => scheme.onSurface;
  Color get dim => scheme.onSurfaceVariant;
  Color get line => scheme.outlineVariant;
  Color get paper => scheme.surfaceContainer;
  Color get page => scheme.surface;
  Color get ice => dark ? blue : const Color(0xff006c9b);
  Color get heat => dark ? amber : const Color(0xffad4b09);
}

TextStyle strong(
  double size, {
  Color? color,
  double spacing = 0,
  double? height,
  FontWeight weight = FontWeight.w700,
}) => TextStyle(
  fontFamily: 'Exo',
  fontVariations: [FontVariation('wght', weight.value.toDouble())],
  fontWeight: weight,
  color: color,
  fontSize: size,
  letterSpacing: spacing,
  height: height,
);

TextStyle speed(
  double size,
  Color color, {
  bool italic = false,
  double? height,
  double spacing = 0,
}) => TextStyle(
  fontFamily: 'Tomorrow',
  fontWeight: italic ? FontWeight.w900 : FontWeight.w700,
  fontStyle: italic ? FontStyle.italic : FontStyle.normal,
  fontSize: size,
  color: color,
  letterSpacing: spacing,
  height: height,
);

class Slashes extends StatelessWidget {
  const Slashes({super.key, required this.color, this.size = 14});
  final Color color;
  final double size;
  @override
  Widget build(BuildContext context) => Transform(
    transform: Matrix4.skewX(-.31),
    alignment: Alignment.center,
    child: Row(
      mainAxisSize: MainAxisSize.min,
      children: [
        for (final alpha in [1.0, .56, .23])
          Container(
            width: size * .24,
            height: size,
            margin: EdgeInsets.symmetric(horizontal: size * .09),
            color: color.withValues(alpha: alpha),
          ),
      ],
    ),
  );
}

class Section extends StatelessWidget {
  const Section(this.title, {super.key, this.icon, this.trailing});
  final String title;
  final IconData? icon;
  final Widget? trailing;
  @override
  Widget build(BuildContext context) => Padding(
    padding: const EdgeInsets.only(top: 19, bottom: 9),
    child: Row(
      children: [
        if (icon != null)
          Icon(icon, size: 18, color: context.accent)
        else
          Slashes(color: context.accent),
        const SizedBox(width: 9),
        Expanded(child: Text(title, style: strong(17, spacing: .12))),
        ?trailing,
      ],
    ),
  );
}

class Panel extends StatelessWidget {
  const Panel({super.key, required this.children});
  final List<Widget> children;
  @override
  Widget build(BuildContext context) {
    if (children.isEmpty) return const SizedBox.shrink();
    return Padding(
      padding: const EdgeInsets.only(bottom: 9),
      child: Material(
        color: context.paper,
        clipBehavior: Clip.antiAlias,
        shape: RoundedRectangleBorder(
          borderRadius: BorderRadius.circular(16),
          side: BorderSide(color: context.line),
        ),
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            for (int i = 0; i < children.length; i++) ...[
              if (i > 0)
                Divider(
                  height: 1,
                  thickness: .65,
                  indent: 15,
                  endIndent: 15,
                  color: context.line,
                ),
              children[i],
            ],
          ],
        ),
      ),
    );
  }
}

class Note extends StatelessWidget {
  const Note(this.text, {super.key});
  final String text;
  @override
  Widget build(BuildContext context) => Padding(
    padding: const EdgeInsets.fromLTRB(2, 4, 2, 10),
    child: Text(
      text,
      style: TextStyle(color: context.dim, fontSize: 13, height: 1.45),
    ),
  );
}

class Entry extends StatelessWidget {
  const Entry(
    this.label, {
    super.key,
    this.hint,
    this.value,
    this.icon,
    this.toggle,
    this.onTap,
    this.onHelp,
  });
  final String label;
  final String? hint, value;
  final IconData? icon;
  final VoidCallback? onTap, onHelp;
  final bool? toggle;

  @override
  Widget build(BuildContext context) => InkWell(
    onTap: onTap,
    child: Container(
      constraints: const BoxConstraints(minHeight: 56),
      padding: const EdgeInsets.symmetric(horizontal: 14),
      child: LayoutBuilder(
        builder: (context, box) {
          final narrow =
              box.maxWidth < 290 ||
              MediaQuery.textScalerOf(context).scale(14) > 18;
          final stacked = value != null && (narrow || value!.length > 22);
          final right = Text(
            value ?? '',
            textAlign: stacked ? TextAlign.start : TextAlign.end,
            style: strong(
              14,
              weight: FontWeight.w600,
              color: onTap == null ? context.text : context.accent,
            ),
          );
          return Row(
            children: [
              if (icon != null) ...[
                Container(
                  width: 36,
                  height: 36,
                  decoration: BoxDecoration(
                    borderRadius: BorderRadius.circular(11),
                    color: context.accent.withValues(alpha: .085),
                  ),
                  child: Icon(icon, size: 19, color: context.accent),
                ),
                const SizedBox(width: 12),
              ],
              Expanded(
                child: Padding(
                  padding: const EdgeInsets.symmetric(vertical: 13),
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.start,
                    children: [
                      Text(
                        label,
                        style: strong(
                          15,
                          weight: FontWeight.w600,
                          color: icon == null && onTap == null && value != null
                              ? context.dim
                              : context.text,
                        ),
                      ),
                      if (hint != null && hint!.isNotEmpty)
                        Padding(
                          padding: const EdgeInsets.only(top: 3),
                          child: Text(
                            hint!,
                            style: TextStyle(
                              fontSize: 12.5,
                              height: 1.35,
                              color: context.dim,
                            ),
                          ),
                        ),
                      if (stacked)
                        Padding(
                          padding: const EdgeInsets.only(top: 3),
                          child: right,
                        ),
                    ],
                  ),
                ),
              ),
              if (onHelp != null)
                IconButton(
                  onPressed: onHelp,
                  tooltip: label,
                  icon: Icon(LucideIcons.info, color: context.dim, size: 17),
                ),
              if (value != null && !stacked) ...[
                const SizedBox(width: 8),
                ConstrainedBox(
                  constraints: BoxConstraints(maxWidth: box.maxWidth * .39),
                  child: right,
                ),
              ],
              if (toggle != null)
                Switch(
                  value: toggle!,
                  onChanged: onTap == null ? null : (_) => onTap!(),
                )
              else if (onTap != null)
                Padding(
                  padding: const EdgeInsets.only(left: 6),
                  child: Icon(
                    LucideIcons.chevronRight,
                    size: 17,
                    color: context.dim,
                  ),
                ),
            ],
          );
        },
      ),
    ),
  );
}

class Metrics extends StatelessWidget {
  const Metrics(this.items, {super.key});
  final List<(String, String)> items;
  @override
  Widget build(BuildContext context) => Panel(
    children: [
      Padding(
        padding: const EdgeInsets.symmetric(horizontal: 6, vertical: 19),
        child: Row(
          children: [
            for (final (i, item) in items.indexed) ...[
              if (i != 0) Container(width: 1, height: 34, color: context.line),
              Expanded(
                child: Padding(
                  padding: const EdgeInsets.symmetric(horizontal: 6),
                  child: Column(
                    children: [
                      FittedBox(
                        fit: BoxFit.scaleDown,
                        child: Text(
                          item.$2,
                          style: strong(
                            20,
                            color: [
                              context.accent,
                              context.ice,
                              context.heat,
                            ][i % 3],
                          ),
                        ),
                      ),
                      const SizedBox(height: 5),
                      Text(
                        item.$1,
                        textAlign: TextAlign.center,
                        style: TextStyle(color: context.dim, fontSize: 12),
                      ),
                    ],
                  ),
                ),
              ),
            ],
          ],
        ),
      ),
    ],
  );
}

Future<void> messageBox(
  BuildContext context,
  String title,
  String message, {
  String close = 'OK',
}) => showDialog<void>(
  context: context,
  builder: (ctx) => AlertDialog(
    title: Text(title, style: strong(20)),
    content: SingleChildScrollView(child: SelectableText(message)),
    actions: [
      TextButton(onPressed: () => Navigator.pop(ctx), child: Text(close)),
    ],
  ),
);

Future<void> explain(BuildContext context, Console c, String key) {
  final (title, body) = c.help(key);
  return messageBox(context, title, body, close: c.t('close'));
}

Future<bool> confirm(
  BuildContext context,
  Console c,
  String title,
  String message,
) async =>
    await showDialog<bool>(
      context: context,
      builder: (ctx) => AlertDialog(
        title: Text(title, style: strong(20)),
        content: SingleChildScrollView(child: Text(message)),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(ctx, false),
            child: Text(c.l('Hủy', 'Cancel')),
          ),
          FilledButton(
            onPressed: () => Navigator.pop(ctx, true),
            child: Text(c.t('apply')),
          ),
        ],
      ),
    ) ??
    false;

Future<String?> pick(
  BuildContext context,
  String title,
  Map<String, String> options,
  String current,
) => showModalBottomSheet<String>(
  context: context,
  showDragHandle: true,
  useSafeArea: true,
  builder: (ctx) => SafeArea(
    top: false,
    child: Column(
      mainAxisSize: MainAxisSize.min,
      children: [
        Padding(
          padding: const EdgeInsets.fromLTRB(18, 0, 18, 14),
          child: Text(title, style: strong(18)),
        ),
        Flexible(
          child: ListView(
            shrinkWrap: true,
            children: [
              for (final entry in options.entries)
                ListTile(
                  title: Text(entry.value),
                  selected: entry.key == current,
                  trailing: entry.key == current
                      ? const Icon(LucideIcons.check)
                      : null,
                  onTap: () => Navigator.pop(ctx, entry.key),
                ),
            ],
          ),
        ),
      ],
    ),
  ),
);

class PageHeading extends StatelessWidget {
  const PageHeading(this.title, {super.key});
  final String title;

  @override
  Widget build(BuildContext context) => Padding(
    padding: const EdgeInsets.only(top: 2, bottom: 17),
    child: Row(
      children: [
        Expanded(
          child: CustomPaint(
            size: const Size.fromHeight(26),
            painter: _Trace(context.accent, false),
          ),
        ),
        const SizedBox(width: 13),
        ConstrainedBox(
          constraints: BoxConstraints(
            maxWidth: MediaQuery.sizeOf(context).width * .64,
          ),
          child: FittedBox(
            fit: BoxFit.scaleDown,
            child: Text(
              title.toUpperCase(),
              key: const Key('page-title'),
              style: strong(23, spacing: .7, weight: FontWeight.w800),
            ),
          ),
        ),
        const SizedBox(width: 13),
        Expanded(
          child: CustomPaint(
            size: const Size.fromHeight(26),
            painter: _Trace(context.accent, true),
          ),
        ),
      ],
    ),
  );
}

class _Trace extends CustomPainter {
  const _Trace(this.color, this.flip);
  final Color color;
  final bool flip;
  @override
  void paint(Canvas c, Size size) {
    final w = size.width;
    if (w < 20) return;
    if (flip) {
      c.translate(w, 0);
      c.scale(-1, 1);
    }
    final brush = Paint()
      ..shader = LinearGradient(
        colors: [color.withValues(alpha: .08), color],
      ).createShader(Offset.zero & size)
      ..strokeWidth = 1.2
      ..style = PaintingStyle.stroke;
    c.drawPath(
      Path()
        ..moveTo(0, 17)
        ..lineTo(w * .49, 17)
        ..lineTo(w * .49 + 7, 10)
        ..lineTo(w - 18, 10),
      brush,
    );
    brush.strokeWidth = 3;
    for (int i = 0; i < 2; i++) {
      c.drawLine(Offset(w - 13 + i * 7, 19), Offset(w - 8 + i * 7, 7), brush);
    }
  }

  @override
  bool shouldRepaint(_Trace old) => old.color != color || old.flip != flip;
}
