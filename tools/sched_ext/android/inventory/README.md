# DoraCore kernel inventory

The app ships a compact, read-only snapshot in `assets/kernel.json`.
Run these commands from the kernel repository root with Python 3.9+ and Git.

```sh
python3 tools/sched_ext/android/inventory/generate.py
python3 -B tools/sched_ext/android/inventory/test_generate.py
python3 tools/sched_ext/android/inventory/generate.py --check
```

The declaration index uses the committed kernel sources at
`d807bb2a3f9b`. The build metadata and offline QEMU inventory still describe
`dbd4cbb5081e`. Use `--source-revision FULL_SHA` to select another source tree.
For a custom build directory, the default source revision is that build's HEAD.

The default input directory is `.build/mayfly-scx-dbd4cbb5081e`. For another
ARM64 build, pass `--build DIR`. Keep the generated `.config`, `modules.order`
and a plain-text `HEAD` containing the 40-character commit ID of the source
together. The Git object database must contain that commit and its tree. The
generator reads Git blobs directly so local edits and case-insensitive checkouts
cannot change line references. The check command compares the entire regenerated
asset byte for byte.

## Interpreting results

- `revision` is the source commit recorded by the reference build.
- `source_revision` records the Git commit used to generate `interfaces`.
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

## Compare device exports

Export the unfiltered sys, sysctl, proc (vendor) and controls lists on one
rooted device using the download button in Kernel explorer. Keep the four
reports together. Pass the actual filenames from the Android picker to this
command from the Flutter project root.

```sh
python3 -B inventory/compare_device.py sys.json sysctl.json proc.json controls.json --out new-report
python3 -B -m unittest discover -s inventory
```

The script only reads the JSON files and the app registry. It does not open
any path reported by the device. Use a new directory for each report.
`paths.tsv` groups matches by full path. `summary.json` lists missing or
filtered inputs, the number of matched templates and unseen templates.
Conflicting modes indicate inconsistent snapshots. Capture the files again
after switching governors or loading kernel modules. Different aliases can
refer to one physical attribute. Counts are paths, not distinct actions.

- `advanced-rule` identifies a match in controls.tsv.
- `linked-editor` means that a BDI byte or whole-percent entry has a
  readable and writable fine-ratio sibling in the sysfs scan. The app
  edits that sibling in ppm. Legacy ARP and NDP rows link to a millisecond
  or byte editor only when the same report contains the readable and
  writable sibling on the same interface and in the same IP family.
  Count these paths separately from controls.
- `dedicated-editor` identifies paths covered by another Toolkit page.
- `action-candidate` marks the two per-cache SLUB operations. A mode match
  cannot prove the driver will accept a command. Live execution requires a
  separate capability check and user confirmation. There is no readback.
- `metadata-only` means a readable path with a write bit has no matching
  editor. It can be a command, driver diagnostic, dynamic value or another
  alias. Review each driver's interface before adding a rule.
- `no-write-bit` and `write-only` describe file modes. SELinux, the device
  state and the driver still determine whether a request will succeed.

The app also ships `assets/qemu.tsv`, a sorted list of unique mode and path
pairs from DoraCore 6.6.166-rc1 ARM64 on QEMU with two virtual CPUs. The file
combines sysfs, sysctl and vendor procfs scans from that guest. It contains
no node values. JSON exports of this offline list use origin `qemu`, which
the device comparator rejects to avoid mixing guest and phone evidence.

The separate `assets/qemu-controls.tsv` records the 2,157 paths and modes
returned by the controls scan on that same two-CPU configuration. The
offline index requires an exact match before showing an advanced editor.
A device may expose `power/autosuspend_delay_ms` and reject reads with EIO.
The optional Autosuspend filter checks only the delay files under
registered devices. It reports status without returning values. The sysfs
inventory and its exports remain metadata-only. To replay evidence of
readability, include a separate controls export in the comparison.

Sysfs and controls exports can include a top-level `aliases` object mapping
canonical paths in the exported rows to registered class or block paths.
The row columns remain unchanged. The comparator checks the two paths, uses
only the alias from the captured metadata for matching, and emits an alias
column. It rejects conflicting aliases and mode changes across input files.
No host symlinks or paths from an export are opened.

### Replay a private device capture

Run `DORACORE_CAPTURE=/local/path flutter test test/device_capture_test.dart`
from the Android project to check both parsing and export against a known
capture. Without that variable the capture test is skipped. The directory
must contain `sys.txt`, `sysctl.txt`, `proc.txt` and `controls.txt` with
unaltered tab-separated scan output, including the DC_STATUS trailer.
Provide `summary.json` from the comparator for the same scans. Keep the
original paths and captures outside the repository.

BQL names use a recursive device path, a single network interface and a
decimal TX queue index. For sysfs inventories, require both the interface
uevent and the queue inflight entry. The controls scan checks these siblings
on the running kernel. A rule match does not establish driver accounting.

Steering controls require the interface uevent and ifindex entries. Both
XPS masks also require the corresponding attribute on TX queue 1. RPS
and RFS use RX queues. The offline capture only has single TX queues.

For rows marked `metadata-only`, the group column describes the path type.
The counts in `metadata_groups` cover only these rows. The category is a
navigation aid and grants no read or write access. Replaying an older scan
against a newer registry checks name and permission matches only. Aliases
missing from the original scan cannot be inferred from an unverified path.

Device wakeup rows require a device uevent and its power/wakeup_count.
ASoC power-down delays require a uevent and dapm_widget on the same runtime.
The workqueue CPU mask requires per_cpu and max_active. The live editor
checks their values before applying changes. Matches in an offline capture
only identify candidates for these checks.
