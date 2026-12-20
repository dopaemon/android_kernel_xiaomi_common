# SPDX-License-Identifier: GPL-2.0-only
import json
import unittest

from generate import TARGET, config_values, declarations, modules


class InventoryTests(unittest.TestCase):
    def test_erofs_attributes(self):
        blob = b"""EROFS_ATTR_FEATURE(metabox);
EROFS_ATTR_RW_UI(dir_ra_bytes, erofs_sb_info);
EROFS_ATTR_FUNC(drop_caches, 0200);
"""
        self.assertEqual(list(declarations("fs/erofs/sysfs.c", blob)), [
            ("fs/erofs/sysfs.c:1", "sysfs", "metabox", "0444"),
            ("fs/erofs/sysfs.c:2", "sysfs", "dir_ra_bytes", "0644"),
            ("fs/erofs/sysfs.c:3", "sysfs", "drop_caches", "0200"),
        ])

    def test_config_flags_and_privacy(self):
        source = """
CONFIG_BUILTIN=y
CONFIG_LOADABLE=m
CONFIG_TUNING=0
CONFIG_HEX=0x100
CONFIG_STRING="my-value"
CONFIG_EXCLUDED=n
# CONFIG_DISABLED is not set
CONFIG_PATH="/Users/private/source"
CONFIG_CUSTOM="/private/file"
CONFIG_TOKEN="sensitive"
CONFIG_CMDLINE="secret"
CONFIG_MODULE_SIG_KEY="keys/private.pem"
"""
        self.assertEqual(config_values(source), {
            "CONFIG_BUILTIN": "y", "CONFIG_LOADABLE": "m", "CONFIG_TUNING": "0",
            "CONFIG_HEX": "0x100", "CONFIG_STRING": "my-value",
        })

    def test_modules_preserve_order(self):
        self.assertEqual(modules("z.o\nz.ko\na/sub.ko\n"), ["z.ko", "a/sub.ko"])
        for invalid in ("/private/foo.o", "a/../foo.o", "a.S"):
            with self.assertRaises(ValueError):
                modules(invalid)

    def test_shipped_asset(self):
        data = json.loads(TARGET.read_bytes())
        self.assertEqual(set(data), {"revision", "source_revision", "config", "modules", "interfaces"})
        self.assertRegex(data["source_revision"], "^[a-f0-9]{40}$")
        self.assertTrue(any(row[0].startswith("mm/damon/sysfs.c:") and row[2] == "refresh_ms"
                            for row in data["interfaces"]))
        self.assertRegex(data["revision"], "^[a-f0-9]{40}$")
        self.assertEqual(data["config"]["CONFIG_ARM64"], "y")
        self.assertEqual(data["config"]["CONFIG_SCHED_BORE"], "y")
        self.assertEqual(data["config"]["CONFIG_SCHED_CLASS_EXT"], "y")
        self.assertIn("kernel/sched/walt/sched-walt.ko", data["modules"])
        self.assertEqual(modules("\n".join(data["modules"])), data["modules"])
        for name, value in data["config"].items():
            self.assertTrue(name.startswith("CONFIG_"))
            self.assertIsInstance(value, str)
            self.assertNotEqual(value, "n")
            self.assertNotIn("/", value)
        pairs = set()
        for path, kind, key, mode in data["interfaces"]:
            self.assertRegex(path, r"^[^/:][^:]*\.[ch]:[1-9][0-9]*$")
            self.assertIsInstance(mode, str)
            pairs.add((kind, key))
        for pair in [("sysctl", "sched_bore"), ("sysfs", "hispeed_freq"),
                     ("sysfs", "min_clock_mhz"), ("sysfs", "enable_seq"),
                     ("module_param", "unkillable"), ("sysfs", "night_charging")]:
            self.assertIn(pair, pairs)

    def test_source_references(self):
        source = b'''/* DEVICE_ATTR_RW(example); */
#define CUSTOM(x) __ATTR(x, 0666, s, w)
static const char *text = "module_param(example, int, 0)";
struct ctl_table t[] = {
  { .mode = 0600, .procname = "test" },
  { .procname = "other", .mode = 0444 },
};
static DEVICE_ATTR_ADMIN_RW(admin);
static CLASS_ATTR_RO(version);
static DRIVER_ATTR_WO(run);
static struct kobj_attribute a = __ATTR(state, 0444, show, NULL);
module_param_named(public_name, internal, bool, 0644);
module_param_array_named(labels, arr, charp, NULL,
                        S_IRUGO | S_IWUSR);
__module_param_call(PREFIX, apps, &ops, F(a,b), 0644, -1, 0);
proc_create("test/path", 0640, parent, &ops);
debugfs_create_file("demo", 0600, p, data, &ops);
static GPU_SYSFS_ATTR(gpu_clock, 0444, show, NULL);
QUEUE_RW_ENTRY(queue_ra, "read_ahead_kb");
cpufreq_freq_attr_rw(scaling_max_freq);
'''
        self.assertEqual(list(declarations("f.c", source)), [
            ("f.c:5", "sysctl", "test", "0600"),
            ("f.c:6", "sysctl", "other", "0444"),
            ("f.c:8", "sysfs", "admin", "0600"),
            ("f.c:9", "sysfs", "version", "0444"),
            ("f.c:10", "sysfs", "run", "0200"),
            ("f.c:11", "sysfs", "state", "0444"),
            ("f.c:12", "module_param", "public_name", "0644"),
            ("f.c:13", "module_param", "labels", "S_IRUGO | S_IWUSR"),
            ("f.c:15", "module_param", "apps", "0644"),
            ("f.c:16", "procfs", "test/path", "0640"),
            ("f.c:17", "debugfs", "demo", "0600"),
            ("f.c:18", "sysfs", "gpu_clock", "0444"),
            ("f.c:19", "sysfs", "read_ahead_kb", "0644"),
            ("f.c:20", "sysfs", "scaling_max_freq", "0644"),
        ])


if __name__ == "__main__":
    unittest.main()
