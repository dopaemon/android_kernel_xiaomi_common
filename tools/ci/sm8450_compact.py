#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Select the module closure for a space-constrained Marble installation."""
import argparse
import shutil
import subprocess
from collections import defaultdict
from pathlib import Path


def key(value):
    return Path(value).name.removesuffix(".ko").replace("-", "_")


def read_list(path):
    return [name for line in path.read_text().splitlines()
            if (name := line.partition("#")[0].strip())]


def select(directory, lists, vendor, system):
    names = {}
    for name in vendor + system:
        if key(name) in names:
            raise ValueError(f"ambiguous module name {name}")
        names[key(name)] = name

    edges = defaultdict(set)
    for row in read_list(directory / "modules.dep"):
        module, deps = row.split(":", 1)
        edges[key(module)].update(key(dep) for dep in deps.split())
    if set(edges) != set(names):
        raise ValueError("modules.dep does not describe the full distribution")
    for row in read_list(directory / "modules.softdep"):
        kind, module, *deps = row.split()
        if kind != "softdep":
            raise ValueError(f"unexpected soft dependency {row}")
        # Some soft dependencies are built in or optional for this target.
        if key(module) in names:
            edges[key(module)].update(key(d) for d in deps if key(d) in names)

    # Keep Android's system list except kheaders (debug headers, ~4 MiB).
    # Also keep everything used in recovery or first stage, even if it is
    # already present in vendor_boot. OrangeFox loads from the ROM's DLKM.
    required = {key(name) for name in system if name != "kheaders.ko"}
    for suffix in ("", ".vendor_boot", ".recovery"):
        entries = read_list(lists / ("modules.load" + suffix))
        if not entries:
            raise ValueError(f"empty modules.load{suffix}")
        required.update(key(name) for name in entries)
    # Evolution X init.qti.kernel.rc requests this after vendor.modprobe.
    required.add("block2mtd")
    # These modules are loaded on demand rather than by modules.load.
    optional = {"charger_ulog_glink", "chipreg", "coresight_tmc_sec", "cpucp_log",
                "f_fs_ipc_log", "ofpart", "qcom_cpuss_sleep_stats", "qcom_iommu_debug",
                "snd_soc_hdmi_codec", "synaptics_tcm_core_module",
                "synaptics_tcm_reflash", "synaptics_tcm_spi"}
    required.update(optional & names.keys())
    pending = list(required)
    while pending:
        name = pending.pop()
        if name not in names:
            raise ValueError(f"missing required module {name}")
        for dep in edges[name] - required:
            required.add(dep)
            pending.append(dep)
    return [n for n in vendor if key(n) in required], [n for n in system if key(n) in required]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("work", type=Path)
    parser.add_argument("lists", type=Path)
    parser.add_argument("dist", type=Path)
    args = parser.parse_args()
    work = args.work
    vendor = read_list(work / "vendor.list")
    system = read_list(work / "system.list")
    kept = select(work / "vendor_dlkm/lib/modules", args.lists, vendor, system)
    dest = work / "compact/dist"
    dest.mkdir(parents=True)
    unsigned = []
    for part, original, selected in zip(("vendor", "system"), (vendor, system), kept):
        if not selected:
            raise ValueError(f"empty {part} list")
        (work / f"compact-{part}.list").write_text("".join(n + "\n" for n in selected))
        for name in selected:
            if Path(name).name != name or not name.endswith(".ko"):
                raise ValueError(f"invalid module basename {name}")
            path = dest / name
            shutil.copyfile(args.dist / name, path)
            if not path.read_bytes().endswith(b"~Module signature appended~\n"):
                unsigned.append(path)
        print(f"{part}_dlkm: keeping {len(selected)}/{len(original)} modules")
        print("Optional modules omitted:", " ".join(sorted(set(original) - set(selected))))

    if unsigned:
        subprocess.run(["aarch64-linux-gnu-strip", "--strip-unneeded", "--wildcard",
                        "--keep-symbol=__crc_*", *unsigned], check=True)


if __name__ == "__main__":
    main()
