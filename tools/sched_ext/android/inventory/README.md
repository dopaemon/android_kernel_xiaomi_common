# DoraCore kernel inventory

The app ships a compact, read-only snapshot in `assets/kernel.json`.
Run these commands from the kernel repository root with Python 3.9+ and Git.

```sh
python3 tools/sched_ext/android/inventory/generate.py
python3 -B tools/sched_ext/android/inventory/test_generate.py
python3 tools/sched_ext/android/inventory/generate.py --check
```

The default input directory is `.build/mayfly-scx-dbd4cbb5081e`. For another
ARM64 build, pass `--build DIR`. Keep the generated `.config`, `modules.order`
and a plain-text `HEAD` containing the 40-character commit ID of the source
together. The Git object database must contain that commit and its tree. The
generator reads Git blobs directly so local edits and case-insensitive checkouts
cannot change line references. The check command compares the entire regenerated
asset byte for byte.

## Interpreting results

- `revision` is the source commit recorded by the reference build.
- `config` contains Kconfig option names and their values as strings. Boolean
  and tristate options preserve `y` or `m`, numeric options preserve the original
  decimal or hexadecimal text, and simple strings omit their enclosing quotes.
  Empty, disabled and sensitive string options are omitted. Paths and boot
  command lines are excluded. Review custom configurations before distribution.
- `modules` follows Kbuild's link order with object suffixes normalized to
  `.ko`. The list does not establish whether Android packages or loads a module.
- `interfaces` contains source candidates. Each row records
  `[file:line, kind, symbol, mode]`. The mode field preserves a literal or a C
  expression where possible. An empty mode means unknown or inapplicable.
  A zero permission on a module parameter usually omits its sysfs entry.

The scan covers C sources and headers across the ARM64 tree, common code, drivers
and vendor sources. Other architecture directories, samples, documentation,
build scripts and userspace tools are excluded. The scanner recognizes common
attribute, proc, sysctl, parameter and debug filesystem declarations. It skips
comments and macro templates, follows simple string constants within a file and
records the start line of each declaration.

Conditional compilation, registration success, driver selection, device-tree
matches and runtime permissions are outside this static analysis. Custom macros,
generated names and variable paths may be missed. Declarations from inactive
branches may appear. A source symbol is only a search hint. The app must use
its checked backend to discover and change supported settings on the device.
