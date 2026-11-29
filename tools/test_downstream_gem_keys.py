#!/usr/bin/env python3
"""Check downstream slot lookup against reassignment and ambiguous synthetic views."""
import copy
import unittest
from downstream_gem_keys import resolve


class GemKeys(unittest.TestCase):
    def setUp(self):
        self.doc = {"schema": 1, "compiled": False, "routes": [],
                    "downstream_cam": {"ready": True, "epoch": "0000000000000002",
                                       "bindings": [{"gem": 389, "flow": 5},
                                                    {"gem": 261, "flow": 77}]}}
        self.cam = self.doc["downstream_cam"]

    def test_low_bits_do_not_select_the_slot(self):
        self.assertEqual(261 & 0x7f, 389 & 0x7f)
        self.assertEqual(resolve(self.doc, 261, 389),
                         {"epoch": self.cam["epoch"], "routed_cam_index": 77,
                          "comparison_cam_index": 5})

    def test_rebind_changes_selected_slot(self):
        self.cam["bindings"][1]["flow"] = 19
        self.cam["epoch"] = "0000000000000004"
        self.assertEqual(resolve(self.doc, 261, 389)["routed_cam_index"], 19)

    def test_unavailable_or_ambiguous(self):
        for patch in ({"ready": False}, {"epoch": "ffffffffffffffff"}, {"epoch": "0"},
                      {"bindings": self.cam["bindings"][:1]},
                      {"bindings": self.cam["bindings"] + [{"flow": 13, "gem": 261}]},
                      {"bindings": self.cam["bindings"] + [{"flow": 5, "gem": 101}]}):
            with self.subTest(patch=patch), self.assertRaises(ValueError):
                doc = copy.deepcopy(self.doc)
                doc["downstream_cam"].update(patch)
                resolve(doc, 261, 389)

    def test_invalid_inputs(self):
        for first, second in ((261, 261), (True, 389), (4096, 1), (-1, 389)):
            with self.subTest(first=first, second=second), self.assertRaises(ValueError):
                resolve(self.doc, first, second)
        with self.assertRaises(ValueError):
            resolve({"schema": 1, "routes": []}, 261, 389)


if __name__ == "__main__":
    unittest.main()
