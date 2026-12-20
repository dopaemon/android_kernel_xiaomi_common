// SPDX-License-Identifier: GPL-2.0-only
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:lucide_icons_flutter/lucide_icons.dart';

import 'console.dart';
import 'dashboard.dart';
import 'explorer.dart';
import 'parts.dart';
import 'tuning.dart';

void main() {
  WidgetsFlutterBinding.ensureInitialized();
  LucideIcons.forceCompileTimeTreeShaking();
  runApp(const Toolkit());
}

class Toolkit extends StatefulWidget {
  const Toolkit({super.key, this.console});
  final Console? console;
  @override
  State<Toolkit> createState() => _ToolkitState();
}

ThemeData toolkitTheme(bool dark) {
  final colors =
      ColorScheme.fromSeed(
        seedColor: lime,
        brightness: dark ? Brightness.dark : Brightness.light,
      ).copyWith(
        surface: dark ? black : const Color(0xfff0f3f5),
        surfaceContainer: dark ? const Color(0xff15181e) : Colors.white,
        onSurface: dark ? const Color(0xfff4f6fa) : const Color(0xff0d1016),
        onSurfaceVariant: dark
            ? const Color(0xffa4aab6)
            : const Color(0xff525b67),
        primary: dark ? lime : const Color(0xff447100),
        onPrimary: dark ? black : Colors.white,
        outlineVariant: dark
            ? const Color(0xff292d34)
            : const Color(0xffdce1e7),
      );
  return ThemeData(
    fontFamily: 'Exo',
    useMaterial3: true,
    colorScheme: colors,
    scaffoldBackgroundColor: colors.surface,
    splashFactory: InkRipple.splashFactory,
    dividerColor: colors.outlineVariant,
    dialogTheme: DialogThemeData(backgroundColor: colors.surfaceContainer),
    bottomSheetTheme: BottomSheetThemeData(
      backgroundColor: colors.surfaceContainer,
      showDragHandle: true,
    ),
    snackBarTheme: SnackBarThemeData(
      behavior: SnackBarBehavior.floating,
      backgroundColor: colors.onSurface,
      contentTextStyle: strong(14, color: colors.surface),
    ),
  );
}

class _ToolkitState extends State<Toolkit> {
  late final Console c = widget.console ?? Console();
  final _messenger = GlobalKey<ScaffoldMessengerState>();
  late final lightTheme = toolkitTheme(false), darkTheme = toolkitTheme(true);

  @override
  void initState() {
    super.initState();
    c.feedback = (title, msg) {
      final ctx = c.navigatorKey.currentContext;
      if (ctx == null) return;
      if (title.isEmpty) {
        _messenger.currentState
          ?..hideCurrentSnackBar()
          ..showSnackBar(SnackBar(content: Text(msg)));
      } else {
        messageBox(ctx, title, msg, close: c.t('close'));
      }
    };
    c.init();
  }

  @override
  void dispose() {
    c.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: c,
    builder: (context, child) => MaterialApp(
      debugShowCheckedModeBanner: false,
      title: 'DoraCore Toolkit',
      navigatorKey: c.navigatorKey,
      scaffoldMessengerKey: _messenger,
      theme: lightTheme,
      darkTheme: darkTheme,
      themeMode: c.dark ? ThemeMode.dark : ThemeMode.light,
      home: _Shell(c: c),
    ),
  );
}

class _Shell extends StatefulWidget {
  const _Shell({required this.c});
  final Console c;
  @override
  State<_Shell> createState() => _ShellState();
}

class _ShellState extends State<_Shell> {
  Console get c => widget.c;
  String parent = 'home';
  final scroll = ScrollController();
  static const nav = ['home', 'cpu', 'display', 'battery', 'system'];
  static const icons = [
    LucideIcons.layoutDashboard,
    LucideIcons.gauge,
    LucideIcons.monitor,
    LucideIcons.batteryCharging,
    LucideIcons.slidersHorizontal,
  ];

  void go(String next) {
    if (scroll.hasClients) scroll.jumpTo(0);
    if (next == c.page) return;
    parent = ['scx', 'gpu'].contains(next) ? c.page : 'home';
    HapticFeedback.selectionClick();
    c.go(next);
  }

  String title(String page) => switch (page) {
    'home' => c.l('Tổng quan', 'Overview'),
    'cpu' => c.l('Hiệu năng', 'Performance'),
    'scx' => c.l('Bộ lập lịch', 'Scheduler'),
    _ => c.t(page),
  };

  @override
  void dispose() {
    scroll.dispose();
    super.dispose();
  }

  void settings() => showModalBottomSheet<void>(
    context: context,
    useSafeArea: true,
    builder: (ctx) => SafeArea(
      top: false,
      child: ListenableBuilder(
        listenable: c,
        builder: (context, _) => SingleChildScrollView(
          padding: const EdgeInsets.fromLTRB(18, 0, 18, 20),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            mainAxisSize: MainAxisSize.min,
            children: [
              Text(c.l('Tùy chỉnh', 'Settings'), style: strong(23)),
              const SizedBox(height: 15),
              Panel(
                children: [
                  Entry(
                    c.l('Giao diện tối', 'Dark theme'),
                    icon: LucideIcons.moon,
                    toggle: c.dark,
                    onTap: c.toggleTheme,
                  ),
                  Entry(
                    c.l('Ngôn ngữ', 'Language'),
                    icon: LucideIcons.languages,
                    value: c.l('Tiếng Việt', 'English'),
                    onTap: c.toggleLanguage,
                  ),
                  Entry(
                    title('info'),
                    icon: LucideIcons.smartphone,
                    onTap: () {
                      Navigator.pop(ctx);
                      go('info');
                    },
                  ),
                ],
              ),
              if (c.root) ...savedSettings(context, c),
              Center(
                child: Text(
                  'DORACORE  /  4.0.0',
                  style: speed(11, context.dim, spacing: 1.25),
                ),
              ),
            ],
          ),
        ),
      ),
    ),
  );

  Widget header(BuildContext context) {
    final nested = !nav.contains(c.page);
    return SizedBox(
      height: 62,
      child: Row(
        children: [
          if (nested) ...[
            IconButton(
              tooltip: MaterialLocalizations.of(context).backButtonTooltip,
              onPressed: () => go(parent),
              icon: const Icon(LucideIcons.arrowLeft),
            ),
            const SizedBox(width: 5),
          ] else ...[
            const SizedBox(width: 17),
          ],
          const BrandMark(),
          const SizedBox(width: 9),
          Expanded(
            child: Align(
              alignment: Alignment.centerLeft,
              child: FittedBox(
                fit: BoxFit.scaleDown,
                child: Text.rich(
                  TextSpan(
                    text: 'DORA',
                    style: speed(19, context.text, italic: true, spacing: -.7),
                    children: [
                      TextSpan(
                        text: 'CORE',
                        style: TextStyle(color: context.accent),
                      ),
                    ],
                  ),
                ),
              ),
            ),
          ),
          IconButton(
            tooltip: c.l('Làm mới', 'Refresh'),
            onPressed: c.busy
                ? null
                : () async {
                    await c.refresh();
                    if (mounted && !c.busy) {
                      c.feedback?.call(
                        '',
                        c.error.isEmpty
                            ? c.l('Đã cập nhật số liệu', 'Readings updated')
                            : c.error,
                      );
                    }
                  },
            icon: c.busy
                ? const SizedBox.square(
                    dimension: 19,
                    child: CircularProgressIndicator(strokeWidth: 2),
                  )
                : const Icon(LucideIcons.refreshCw, size: 19),
          ),
          IconButton(
            tooltip: c.l('Tùy chỉnh', 'Settings'),
            onPressed: settings,
            icon: const Icon(LucideIcons.settings, size: 22),
          ),
          const SizedBox(width: 6),
        ],
      ),
    );
  }

  Widget navigation(BuildContext context) {
    final active = switch (c.page) {
      'gpu' || 'scx' => 'cpu',
      'info' => 'home',
      _ => c.page,
    };
    return DecoratedBox(
      decoration: BoxDecoration(
        color: context.dark ? const Color(0xff111419) : Colors.white,
        border: Border(top: BorderSide(color: context.line)),
      ),
      child: Row(
        children: [
          for (final (i, id) in nav.indexed)
            Expanded(
              child: Builder(
                builder: (ctx) {
                  final selected = active == id;
                  final color = selected ? ctx.accent : ctx.dim;
                  return Semantics(
                    selected: selected,
                    button: true,
                    child: InkWell(
                      key: Key('nav-$id'),
                      onTap: () => go(id),
                      child: Column(
                        mainAxisSize: MainAxisSize.min,
                        children: [
                          AnimatedContainer(
                            duration: const Duration(milliseconds: 230),
                            width: selected ? 33 : 0,
                            height: 2,
                            decoration: BoxDecoration(
                              color: color,
                              boxShadow: selected
                                  ? [
                                      BoxShadow(
                                        color: color.withValues(alpha: .65),
                                        blurRadius: 10,
                                      ),
                                    ]
                                  : [],
                            ),
                          ),
                          const SizedBox(height: 12),
                          Icon(icons[i], color: color, size: 22),
                          const SizedBox(height: 5),
                          Padding(
                            padding: const EdgeInsets.symmetric(horizontal: 3),
                            child: FittedBox(
                              fit: BoxFit.scaleDown,
                              child: Text(
                                title(id),
                                style: strong(
                                  11.5,
                                  color: color,
                                  weight: selected
                                      ? FontWeight.w700
                                      : FontWeight.w500,
                                ),
                              ),
                            ),
                          ),
                          const SizedBox(height: 11),
                        ],
                      ),
                    ),
                  );
                },
              ),
            ),
        ],
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    final home = c.page == 'home';
    final overlay =
        (context.dark ? SystemUiOverlayStyle.light : SystemUiOverlayStyle.dark)
            .copyWith(
              statusBarColor: Colors.transparent,
              systemNavigationBarColor: Colors.transparent,
            );
    return PopScope(
      canPop: home,
      onPopInvokedWithResult: (didPop, _) {
        if (!didPop && !home) go(parent);
      },
      child: AnnotatedRegion<SystemUiOverlayStyle>(
        value: overlay,
        child: Scaffold(
          body: SafeArea(
            child: Center(
              child: ConstrainedBox(
                constraints: const BoxConstraints(maxWidth: 680),
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.stretch,
                  children: [
                    header(context),
                    Expanded(
                      child: RefreshIndicator(
                        onRefresh: () => c.refresh(),
                        child: SingleChildScrollView(
                          controller: scroll,
                          physics: const AlwaysScrollableScrollPhysics(),
                          padding: const EdgeInsets.fromLTRB(16, 6, 16, 24),
                          child: KeyedSubtree(
                            key: ValueKey(c.page),
                            child: Column(
                              crossAxisAlignment: CrossAxisAlignment.stretch,
                              children: [
                                if (!home) PageHeading(title(c.page)),
                                if (!home && !c.root) RootButton(c),
                                if (c.error.isNotEmpty && !home) ErrorLine(c),
                                if (!home && !c.root)
                                  const SizedBox(height: 12),
                                if (home)
                                  Dashboard(c, go)
                                else if (c.page == 'scx')
                                  Scheduler(c)
                                else
                                  tuningPage(context, c, go),
                                if (!home && c.page != 'info')
                                  Panel(
                                    children: [
                                      Entry(
                                        c.l(
                                          'Tinh chỉnh nâng cao',
                                          'Advanced controls',
                                        ),
                                        icon: LucideIcons.folderSearch,
                                        onTap: () => openExplorer(
                                          context,
                                          c,
                                          go,
                                          group: switch (c.page) {
                                            'scx' => 'cpu',
                                            'system' => null,
                                            _ => c.page,
                                          },
                                        ),
                                      ),
                                    ],
                                  ),
                              ],
                            ),
                          ),
                        ),
                      ),
                    ),
                    navigation(context),
                  ],
                ),
              ),
            ),
          ),
        ),
      ),
    );
  }
}

class BrandMark extends StatelessWidget {
  const BrandMark({super.key});
  @override
  Widget build(BuildContext context) =>
      CustomPaint(size: const Size(34, 28), painter: _Mark(context.accent));
}

class _Mark extends CustomPainter {
  _Mark(this.color);
  final Color color;
  @override
  void paint(Canvas c, Size size) {
    final path = Path()
      ..moveTo(6, 2)
      ..lineTo(27, 2)
      ..lineTo(34, 9)
      ..lineTo(26, 23)
      ..lineTo(20, 26)
      ..lineTo(0, 26)
      ..lineTo(8, 12)
      ..lineTo(15, 12)
      ..lineTo(11, 19)
      ..lineTo(21, 19)
      ..lineTo(26, 10)
      ..lineTo(24, 8)
      ..lineTo(3, 8)
      ..close();
    c.drawPath(path, Paint()..color = color);
  }

  @override
  bool shouldRepaint(_Mark old) => old.color != color;
}
