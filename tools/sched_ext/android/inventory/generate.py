#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Index an ARM64 Kbuild output and declarations from a recorded Git revision.

Run python3 tools/sched_ext/android/inventory/generate.py [--build DIR] [--check]
from any directory. DIR must contain .config, modules.order and HEAD (full SHA).
No checkout, device access, compiler or third-party package is required.
"""
import argparse
import collections
import json
import re
import subprocess
from pathlib import Path, PurePosixPath

ROOT = Path(__file__).resolve().parents[4]
BUILD = ROOT / ".build/mayfly-scx-dbd4cbb5081e"
TARGET = Path(__file__).resolve().parents[1] / "assets/kernel.json"
PRIVATE = re.compile(
    r"(?:^|_)(?:CMDLINE|SALT|SEQUENCE|HOSTNAME|UNAME_OVERRIDE|PASSWORD|PASSWD|"
    r"SECRET|TOKEN|KEYS?|CERTS?|SIGNATURE|PRIVATE|PATH|SOURCE)(?:_|$)"
)


def config_values(text):
    """Only publish flags, numbers and simple non-sensitive string values."""
    entries = {}
    for line in text.splitlines():
        key, _, raw = line.partition("=")
        if not re.fullmatch(r"CONFIG_[a-zA-Z0-9_]+", key):
            continue
        if raw.startswith('"') and raw.endswith('"'):
            value = raw[1:-1]
            if (not value or PRIVATE.search(key)
                    or not re.fullmatch(r"[a-zA-Z0-9,_.+() -]{1,192}", value)):
                continue
        elif re.fullmatch(r"[ym]|-?[0-9]+|0[xX][0-9a-fA-F]+", raw):
            value = raw
        else:
            continue
        entries[key] = value
    return dict(sorted(entries.items()))


def modules(text):
    """Kbuild may list .o before modfinal, or .ko after it."""
    result = []
    for path in text.splitlines():
        if not path.strip():
            continue
        name = PurePosixPath(path)
        if (name.is_absolute() or ".." in name.parts or name.suffix not in {".ko", ".o"}
                or not re.fullmatch(r"[\w./+-]+", path)):
            raise ValueError("expected a relative module path")
        result.append(str(name.with_suffix(".ko")))
    return list(dict.fromkeys(result))


def sources(revision):
    """Use Git blobs so uncommitted edits and case-folding filesystems cannot change evidence."""
    if not re.fullmatch("[a-f0-9]{40}", revision):
        raise ValueError("expected the full Git commit in HEAD")
    tree = subprocess.check_output(
        ["git", "ls-tree", "-rz", revision], cwd=ROOT
    )
    with subprocess.Popen(
        ["git", "cat-file", "--batch"], cwd=ROOT,
        stdin=subprocess.PIPE, stdout=subprocess.PIPE,
    ) as stream:
        for item in tree.split(b"\0"):
            if not item.startswith(b"100") or not item.endswith((b".c", b".h")):
                continue
            header, path = item.split(b"\t", 1)
            if path.startswith((b"tools/", b"samples/", b"scripts/", b"Documentation/")):
                continue
            if path.startswith(b"arch/") and not path.startswith(b"arch/arm64/"):
                continue
            oid = header.split()[-1]
            stream.stdin.write(oid + b"\n")
            stream.stdin.flush()
            obj, kind, size = stream.stdout.readline().split()
            if kind != b"blob" or oid != obj:
                raise ValueError("invalid Git object")
            blob = stream.stdout.read(int(size))
            if stream.stdout.read(1) != b"\n":
                raise ValueError("incomplete Git object")
            yield path.decode("utf-8"), blob
        stream.stdin.close()
        if stream.wait():
            raise RuntimeError("git cat-file failed")


# These macros use the first argument as the public name and the second as
# permissions, except when the suffix fixes the mode. Others are handled below.
ATTRS = (
    "__ATTR", "__BIN_ATTR", "BIN_ATTR", "DEVICE_ATTR", "CLASS_ATTR",
    "DRIVER_ATTR", "BUS_ATTR", "KOBJ_ATTR", "KERNEL_ATTR", "SYSFS_ATTR",
    "GPU_SYSFS_ATTR", "SENSOR_ATTR", "SENSOR_DEVICE_ATTR", "SENSOR_ATTR_2",
    "SENSOR_DEVICE_ATTR_2", "IIO_ATTR", "IIO_DEVICE_ATTR", "POWER_ATTR",
    "WALTGOV_ATTR", "SLAB_ATTR", "KSM_ATTR", "UKSM_ATTR", "XFS_SYSFS_ATTR",
    "CONFIGFS_ATTR", "CONFIGFS_BIN_ATTR", "cpufreq_freq_attr", "core_ctl_attr",
    "input_boost_attr", "gov_attr", "define_one_global", "define_one",
)
MODES = {"RO": "0444", "RW": "0644", "WO": "0200", "ADMIN_RO": "0400", "ADMIN_RW": "0600"}
PARAMS = {
    "module_param", "module_param_unsafe", "module_param_named", "module_param_named_unsafe",
    "module_param_cb", "module_param_cb_unsafe", "module_param_call", "module_param_string",
    "module_param_array", "module_param_array_named", "module_param_hw", "module_param_hw_named",
    "module_param_hw_array", "core_param", "core_param_unsafe", "__module_param_call",
    "core_param_cb", "postcore_param_cb", "arch_param_cb", "subsys_param_cb",
    "fs_param_cb", "device_param_cb", "late_param_cb",
}
FIXED = {
    "DEVICE_INT_ATTR", "DEVICE_ULONG_ATTR", "DEVICE_BOOL_ATTR", "DEVICE_STRING_ATTR",
    "CLASS_ATTR_STRING", "DEVICE_ATTR_PREALLOC", "DEVICE_ATTR_IGNORE_LOCKDEP",
    "__ATTR_IGNORE_LOCKDEP", "__ATTR_PREALLOC", "__ATTR_RO_MODE", "__ATTR_RW_MODE",
    "cpufreq_freq_attr_ro_perm", "IIO_DEVICE_ATTR_NAMED", "IIO_CONST_ATTR",
    "IIO_CONST_ATTR_NAMED", "IIO_STATIC_CONST_DEVICE_ATTR",
    "EROFS_ATTR_FUNC", "EROFS_ATTR_RW_UI", "EROFS_ATTR_RW_BOOL", "EROFS_ATTR_FEATURE",
    "QUEUE_RO_ENTRY", "QUEUE_RW_ENTRY", "early_param", "__setup", "__setup_param",
    "create_proc_entry", "proc_create", "proc_mkdir", "proc_mkdir_mode", "proc_mkdir_data",
}
MACROS = {name: "" for name in ATTRS}
for _name in ATTRS:
    for _suffix, _mode in MODES.items():
        suffix = _suffix.lower() if _name.islower() else _suffix
        MACROS[f"{_name}_{suffix}"] = _mode

# Limit the expensive lexical scan to files with relevant tokens.
MARKER = re.compile(
    rb"ATTR|attr_|module_param|core_param|early_param|param_cb|proc_create|create_proc_|proc_mkdir|procname|fs_create_|"
    rb"__setup|define_one|QUEUE_[A-Z]+_ENTRY|\.attr\s*="
)
CALL = re.compile(
    r'\b(\w*(?:ATTR\w*|_attr_\w+|_param\w*)|__setup(?:_param)?|define_one\w*'
    r'|QUEUE_(?:RO|RW)_ENTRY|create_proc_entry|proc_(?:create|mkdir)\w*'
    r'|(?:trace|security|debug)fs_create_\w+)\s*\('
)
KNOWN = set(MACROS) | PARAMS | FIXED
TOKEN = re.compile(
    r'/\*.*?\*/|//[^\n]*|"(?:[^"\\\n]|\\.)*"|\'(?:[^\'\\\n]|\\.)*\'|'
    r'^[ \t]*#[ \t]*define\b(?:[^\\\n]|\\.)*',
    re.MULTILINE | re.DOTALL,
)
SYSCTL = re.compile(r'\.procname\s*=\s*("[^"\n]+"|\w+)')
ATTR_FIELD = re.compile(r'\.attr\s*=\s*\{[^{}]*?\.name\s*=\s*("[^"\n]+"|\w+)')
MODE = re.compile(r'\.mode\s*=\s*([^,}\n]+)')
NAME = re.compile(r'[\w.-]+(?:/[\w.-]+)*=?')
PERM = re.compile(r'[\w|()~& +]+')
DEFINITION = re.compile(r'^[ \t]*#\s*define\s+(\w+)\s+"([\w./-]+)"\s*$', re.MULTILINE)


def arguments(text, start):
    depth = 0
    args = []
    for i in range(start, min(len(text), start + 4096)):
        ch = text[i]
        if ch in "([{":
            depth += 1
        elif ch in ")]}" and depth:
            depth -= 1
        elif not depth and ch in ",)":
            args.append(text[start:i].strip())
            if ch == ")":
                return args
            start = i + 1
    return []


def candidate(name, args):
    if len(args) < 1:
        return
    mode = args[1] if len(args) > 1 else ""
    if name == "EROFS_ATTR_FEATURE":
        return "sysfs", args[0], "0444"
    if name in ("EROFS_ATTR_RW_UI", "EROFS_ATTR_RW_BOOL"):
        return "sysfs", args[0], "0644"
    if name in PARAMS:
        if name == "__module_param_call":
            if len(args) >= 5:
                return "module_param", args[1], args[4]
        elif len(args) >= 3:
            return "module_param", args[0], args[-1]
        return
    if name.startswith(("proc_", "create_proc_")):
        return "procfs", args[0], "" if name in ("proc_mkdir", "proc_create_mount_point") else mode
    if name in ("__setup", "early_param", "__setup_param"):
        return "boot_param", args[0], ""
    if name.startswith(("debugfs_", "securityfs_", "tracefs_")):
        if name.endswith(("_dir", "_symlink", "_automount", "_devm_seqfile")):
            mode = ""
        return name.split("_")[0], args[0], mode
    if name.startswith("CONFIGFS_") and len(args) >= 2:
        return "configfs", args[1], MACROS[name] or "0644"
    if name in ("QUEUE_RO_ENTRY", "QUEUE_RW_ENTRY") and len(args) >= 2:
        return "sysfs", args[1], MODES[name.split("_")[1]]
    if name.startswith("IIO_") and "CONST" in name:
        return "sysfs", args[-2] if len(args) > 1 else args[0], "0444"
    if name == "IIO_DEVICE_ATTR_NAMED" and len(args) >= 3:
        return "sysfs", args[1], args[2]
    if name.endswith(("_RO_ATTR", "_RW_ATTR", "_WO_ATTR")):
        key = args[2] if name in ("F2FS_RW_ATTR", "F2FS_RO_ATTR") and len(args) > 2 else args[0]
        return "sysfs", key, MODES[name.split("_")[-2]]
    return "sysfs", args[0], MACROS.get(name) or mode


def declarations(path, blob):
    if not MARKER.search(blob):
        return
    source = blob.decode("utf-8", errors="replace")
    constants = dict(DEFINITION.findall(source))
    # Preserve offsets and newlines. Skip comments, nested calls in strings,
    # and macro templates whose parameter names are not real declarations.
    def mask(m):
        token = m.group()
        if token.startswith('"') and NAME.fullmatch(token[1:-1]):
            return token
        return re.sub(r"[^\n]+", lambda part: " " * len(part.group()), token)
    clean = TOKEN.sub(mask, source)
    rows = []
    for match in CALL.finditer(clean):
        macro = match[1]
        if (macro not in KNOWN and not macro.startswith(
                ("proc_create_", "tracefs_create_", "securityfs_create_", "debugfs_create_"))
                and not macro.endswith(("_RO_ATTR", "_RW_ATTR", "_WO_ATTR"))):
            continue
        attr = candidate(macro, arguments(clean, match.end()))
        if attr:
            rows.append((match.start(), *attr))
    for pattern, kind in ((SYSCTL, "sysctl"), (ATTR_FIELD, "sysfs")):
        for match in pattern.finditer(clean):
            begin = clean.rfind("{", 0, match.end())
            end = clean.find("}", match.end())
            mode = MODE.search(clean, max(begin, match.start() - 600), min(end, match.end() + 600))
            rows.append((match.start(), kind, match[1], mode[1] if mode else ""))
    last, line = 0, 1
    for pos, kind, raw, mode in sorted(rows):
        key = constants.get(raw, raw.strip('"'))
        if not NAME.fullmatch(key) or key == "NULL":
            continue
        if (kind in {"procfs", "debugfs", "securityfs", "tracefs", "boot_param"}
                and raw == key and not key.isupper()):
            continue
        line += source.count("\n", last, pos)
        last = pos
        mode = " ".join(mode.split())
        yield (f"{path}:{line}", kind, key, mode if PERM.fullmatch(mode) else "")


def generate(build, source_revision=None):
    revision = (build / "HEAD").read_text().strip()
    config = config_values((build / ".config").read_text())
    ordered = modules((build / "modules.order").read_text())
    if config.get("CONFIG_ARM64") != "y" or not ordered:
        raise ValueError("expected a configured ARM64 module build")
    source_revision = source_revision or revision
    rows = list(dict.fromkeys(
        row for path, blob in sources(source_revision) for row in declarations(path, blob)
    ))
    if not rows:
        raise ValueError("no interface declarations found")
    return dict(revision=revision, source_revision=source_revision, config=config, modules=ordered, interfaces=rows)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=BUILD)
    parser.add_argument("--check", action="store_true", help="check without writing")
    parser.add_argument("--source-revision", help="full Git SHA for declarations only")
    args = parser.parse_args()
    revision = args.source_revision
    if revision is None and args.build == BUILD:
        revision = "d807bb2a3f9b6240ac4a5469bb8c502160ce7341"
    payload = generate(args.build, revision)
    encoded = json.dumps(payload, ensure_ascii=False, separators=(",", ":")).encode() + b"\n"
    if args.check:
        if TARGET.read_bytes() != encoded:
            raise SystemExit("kernel.json is stale")
    else:
        TARGET.write_bytes(encoded)
    print(f"{len(encoded)} bytes", {k: len(payload[k]) for k in ("config", "modules", "interfaces")})
    print(collections.Counter(row[1] for row in payload["interfaces"]))


if __name__ == "__main__":
    main()
