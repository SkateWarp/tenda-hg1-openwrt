#!/usr/bin/env python3
"""Replay service-graph captures using the production CLI grammar and bounded fixtures."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

TOOL = Path(__file__).with_name("observe_service_graph.sh")
CLASSES = (47, 84, 130, 171, 266, 268, 281, 280, 262)


def scalar(a, value, width, source="native"):
    return f"  attribute {a} source={source} scalar length={width} value={value:0{2*width}x}"


def section(cls, inst, attrs, generation=4):
    return "\n".join([f"ME {cls} instance {inst} (0x{inst:04x}) source=stored state=present known=0xffff",
                      *attrs, "# enumeration=complete scope=declared-stored-local wildcard_instances=not-enumerated "
                      f"instances=1 attributes={len(attrs)} values={len(attrs)} unavailable=0 counted_only=0 masked=0 "
                      f"upload_rows_dropped=0 epoch=7 value_generation_start={generation} "
                      f"value_generation_end={generation} values_sampled_over_time=yes", ""])


class Graph(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.path = Path(self.tmp.name)
        self.bin = self.path / "bin"
        self.bin.mkdir()
        self.cmd = self.bin / "omci-mib"
        self.cmd.write_text('#!/bin/sh\n[ "$#" -eq 2 ] && [ "$1" = dump ] || exit 2\n'
                            'cat "$GRAPH_FIXTURE/$2" || exit 2\n[ "${GRAPH_ERROR:-}" != "$2" ]\n')
        self.cmd.chmod(0o755)
        # Exercise the AWK used on OpenWrt if it is installed on the test host.
        busybox = shutil.which("busybox")
        if busybox:
            (self.bin / "awk").symlink_to(busybox)
        self.env = dict(os.environ, PATH=str(self.bin) + ":" + os.environ["PATH"],
                        GRAPH_FIXTURE=str(self.path))
        fixture = {
            47: [scalar(1,0,2),scalar(3,5,1),scalar(4,19,2),scalar(10,0xdeadbeef13ac,6)],
            84: [scalar(1,int("".join(f"{i:04x}" for i in range(100,112)),16),24),
                 scalar(2,16,1),scalar(3,12,1)],
            130: [scalar(1,257,2),*[scalar(2+p,291+p,2) for p in range(8)],
                  scalar(11,int("053977"*8,16),24),scalar(13,1,1)],
            171: [scalar(1,10,1),scalar(5,5,1),
                  "  attribute 6 source=native table length=16 value=f8000000e8000000400f000000000320",
                  scalar(7,1537,2)],
            266: [scalar(1,7,2),scalar(2,1,1),scalar(3,0,2)],
            268: [scalar(1,261,2),scalar(2,32768,2),scalar(3,3,1),scalar(5,35,2)],
            281: [scalar(1,8,2),scalar(2,1,1), "  attribute 9 source=native table length=12 value=deadbeef13acdeadbeef13ac"],
            280: [scalar(1,4000000000,4),scalar(8,2,1,"profile")],
            262: [scalar(1,261,2)],
        }
        for cls, attrs in fixture.items():
            (self.path / str(cls)).write_text(section(cls, cls+2, attrs))

    def run_tool(self):
        return subprocess.run(["sh",str(TOOL)], env=self.env, capture_output=True, text=True, timeout=20)

    def test_typed_branch_fields_and_privacy(self):
        result = self.run_tool()
        self.assertEqual(0,result.returncode,result.stdout+result.stderr)
        self.assertNotIn("deadbeef",result.stdout)
        self.assertNotIn("value=",result.stdout)
        for p in range(8):
            self.assertIn(f" p{p}={291+p}",result.stdout)
        self.assertIn("dscp_to_pbit="+"01234567"*8,result.stdout)
        self.assertIn("006d,006e,006f forward_op=16 entries=12",result.stdout)
        self.assertIn("cir=4000000000",result.stdout)
        self.assertIn("profile_attrs=8",result.stdout)
        self.assertIn("set_inner=0/100/0",result.stdout)
        self.assertIn("capture=stable-counters",result.stdout)

    def test_empty_evto_table(self):
        (self.path/"171").write_text(section(171,1,["  attribute 6 source=native table length=0 value=-"]))
        result = self.run_tool()
        self.assertEqual(0,result.returncode)
        self.assertIn(" rows=0",result.stdout)

    def test_table_budget_and_masked_attributes(self):
        (self.path/"171").write_text(section(171,1,[
            "  attribute 5 source=profile state=masked",
            "  attribute 6 source=native table length=4112 value="+"00"*4112]))
        result = self.run_tool()
        self.assertNotEqual(0,result.returncode)
        self.assertIn("downstream=masked",result.stdout)
        self.assertEqual(256,sum(line.startswith("evto=") for line in result.stdout.splitlines()))
        self.assertIn("capture=output-limited",result.stdout)

    @unittest.skipUnless(os.environ.get("MIB_GRAPH_TEST_CLI"), "requires the production CLI with synthetic MIB device")
    def test_production_formatter_and_reset(self):
        self.cmd.unlink()
        self.cmd.symlink_to(Path(os.environ["MIB_GRAPH_TEST_CLI"]).resolve())
        result = self.run_tool()
        self.assertEqual(0,result.returncode,result.stderr)
        self.assertIn(" rows=3 associated_me=1537",result.stdout)
        self.assertIn("class=262 instances=12",result.stdout)
        self.env["HG1_MIB_FAULT"]="query-reset"
        result=self.run_tool()
        self.assertNotEqual(0,result.returncode)
        self.assertIn("capture=incomplete",result.stdout)

    def test_changed_generation_epoch_and_incomplete(self):
        f = self.path/"262"
        original = f.read_text()
        for old,new,expected in [("epoch=7","epoch=8","epoch_changed=1"),
                                ("generation_end=4","generation_end=5","value_generation_changed=1"),
                                ("enumeration=complete","enumeration=incomplete","capture=incomplete"),
                                ("ME 262 ","ME 256 ","capture=incomplete")]:
            with self.subTest(change=new):
                f.write_text(original.replace(old,new))
                result=self.run_tool()
                self.assertNotEqual(0,result.returncode)
                self.assertIn(expected,result.stdout)
        f.write_text(original)
        self.env["GRAPH_ERROR"]="47"
        result=self.run_tool()
        self.assertNotEqual(0,result.returncode)
        self.assertIn("capture=incomplete",result.stdout)


if __name__ == "__main__":
    unittest.main()
