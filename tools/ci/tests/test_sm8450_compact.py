#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Run with python3 -B tools/ci/tests/test_sm8450_compact.py."""
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import sm8450_compact as compact


class MarbleModules(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.work = Path(tmp.name)
        self.dep = self.work / "vendor_dlkm/lib/modules"
        self.dep.mkdir(parents=True)
        self.lists = self.work / "lists"
        self.lists.mkdir()
        self.dist = self.work / "dist"
        self.dist.mkdir()
        self.vendor = ["block2mtd.ko", "first.ko", "touch-spi.ko", "panel.ko",
                       "soft.ko", "pre.ko", "post.ko", "unused.ko", "wlan.ko"]
        self.system = ["zram.ko", "kheaders.ko"]
        self.write_load("modules.load", "wlan.ko # required by Android\n")
        self.write_load("modules.load.vendor_boot", "first.ko\n")
        self.write_load("modules.load.recovery", "touch_spi.ko\n")
        (self.dep / "modules.softdep").write_text(
            "softdep panel pre: soft built_in post: post\n"
            "softdep pre pre: touch_spi\n")
        hard = {"touch-spi.ko": "panel.ko", "soft.ko": "pre.ko"}
        (self.dep / "modules.dep").write_text("".join(
            f"/lib/modules/{name}: {hard.get(name, '')}\n"
            for name in self.vendor + self.system))

    def write_load(self, name, content):
        (self.lists / name).write_text(content)

    def select(self):
        return compact.select(self.dep, self.lists, self.vendor, self.system)

    def test_transitive_dependencies_and_original_order(self):
        vendor, system = self.select()
        self.assertEqual(vendor, [n for n in self.vendor if n != "unused.ko"])
        self.assertEqual(system, ["zram.ko"])

    def test_required_kheaders(self):
        self.write_load("modules.load.recovery", "kheaders.ko\n")
        self.assertEqual(self.select()[1], self.system)

    def test_missing_recovery_module(self):
        self.write_load("modules.load.recovery", "missing.ko\n")
        with self.assertRaisesRegex(ValueError, "missing required module missing"):
            self.select()

    def test_empty_boot_list(self):
        self.write_load("modules.load.vendor_boot", "# no modules\n")
        with self.assertRaisesRegex(ValueError, "empty modules.load.vendor_boot"):
            self.select()

    def test_missing_hard_dependency(self):
        with (self.dep / "modules.dep").open("a") as dep:
            dep.write("wlan.ko: missing.ko\n")
        with self.assertRaisesRegex(ValueError, "missing required module missing"):
            self.select()

    def test_incomplete_depmod(self):
        (self.dep / "modules.dep").write_text("wlan.ko:\n")
        with self.assertRaisesRegex(ValueError, "modules.dep"):
            self.select()

    def test_ambiguous_module_names(self):
        self.system.append("touch_spi.ko")
        with self.assertRaisesRegex(ValueError, "ambiguous module"):
            self.select()

    def test_only_strip_unsigned_copies(self):
        for part, names in (("vendor", self.vendor), ("system", self.system)):
            (self.work / f"{part}.list").write_text("\n".join(names))
            for name in names:
                (self.dist / name).write_bytes(b"unsigned")
        signed = b"test fixture~Module signature appended~\n"
        (self.dist / "wlan.ko").write_bytes(signed)
        args = ["compact", str(self.work), str(self.lists), str(self.dist)]
        with patch.object(sys, "argv", args), patch.object(compact.subprocess, "run") as run:
            compact.main()
        run.assert_called_once()
        dest = self.work / "compact/dist"
        self.assertEqual((dest / "wlan.ko").read_bytes(), signed)
        paths = {p for p in run.call_args.args[0] if isinstance(p, Path)}
        self.assertNotIn(dest / "wlan.ko", paths)
        self.assertEqual(paths, set(dest.glob("*.ko")) - {dest / "wlan.ko"})
        self.assertIn(dest / "zram.ko", paths)
        self.assertFalse((dest / "unused.ko").exists())


if __name__ == "__main__":
    unittest.main()
