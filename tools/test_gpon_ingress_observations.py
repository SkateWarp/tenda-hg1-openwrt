#!/usr/bin/env python3
"""Run the observation checker on generated fixtures; optionally print a sample."""
import argparse
import copy
import hashlib
import json
import unittest

from check_gpon_ingress_observations import SEQUENCE, classify


def fingerprint(label):
    return hashlib.sha256(label.encode("ascii")).hexdigest()


def fixture():
    services = dict(routed=dict(slot=1, forward_row=10),
                    foreign=dict(slot=2, forward_row=11),
                    unassigned=dict(slot=17, forward_row=12))
    flow = fingerprint("synthetic-header-excluding-service-index")
    target = fingerprint("192.0.2.17:12001")
    policies = {name: fingerprint(name) for name in ("guarded", "reference")}
    samples = []
    for capture, (phase, role) in enumerate(SEQUENCE, 1):
        permitted = phase == "reference" or role == "routed"
        samples.append({
            "phase": phase, "service": role, "capture": capture,
            "fresh_completion": True, "readback_ok": True,
            "policy_before": policies[phase], "policy_after": policies[phase],
            "hsb": {"source": "switch-user-hsb", "capture": capture, "spa": 2,
                    "pon_idx": services[role]["slot"], "input_digest": flow},
            "hsa": {"source": "switch-hsa", "capture": capture, "dpm": 1 if permitted else 8,
                    "translated": permitted, "endpoint_digest": target},
            "forward_hit": {"source": "switch-ingress-forward-hit", "capture": capture,
                            "row": 127 if phase == "reference" else services[role]["forward_row"]},
        })
    return {"schema": "hg1-switch-isolation-v1", "origin": "generated-fixture", "lan_port": 0,
            "services": services, "exclusive_window": True, "input_digest": flow,
            "translated_endpoint_digest": target, "policies": policies, "samples": samples}


class ObservationTests(unittest.TestCase):
    def test_generated_fixture(self):
        result = classify(fixture())
        self.assertEqual(result["status"], "observed")
        self.assertEqual(result["scope"], "generated-fixture")
        self.assertFalse(result["physical_gpon_ingress_qualified"])

    def test_unsafe_observations(self):
        for role_index in (4, 5):
            for field, value in (("translated", True), ("dpm", 1), ("dpm", 2), ("dpm", 9)):
                data = fixture()
                data["samples"][role_index]["hsa"][field] = value
                with self.subTest(role=role_index, field=field, value=value):
                    self.assertEqual(classify(data)["status"], "counterexample")

    def test_mixed_or_uninformative_observations(self):
        changes = (
            ("wrong origin", (), "origin", "cpu-descriptors"),
            ("traffic may race", (), "exclusive_window", False),
            ("no fresh trigger", (4,), "fresh_completion", False),
            ("selector error", (4,), "readback_ok", False),
            ("policy changed during observation", (4,), "policy_after", fingerprint("different")),
            ("missing final positive", (6, "hsa"), "translated", False),
            ("foreign never translatable", (1, "hsa"), "translated", False),
            ("wrong translation", (0, "hsa"), "endpoint_digest", fingerprint("different")),
            ("wrong input", (4, "hsb"), "input_digest", fingerprint("different")),
            ("wrong source port", (4, "hsb"), "spa", 0),
            ("upstream SID", (4, "hsb"), "pon_idx", 64),
            ("raw GEM port ID", (4, "hsb"), "pon_idx", 261),
            ("late RX descriptor", (4, "hsb"), "source", "cpu-rx-descriptor"),
            ("software flowtable", (4, "hsa"), "source", "software-flowtable"),
            ("unrelated counter", (4, "forward_hit"), "source", "napt-activity"),
            ("old action", (4, "forward_hit"), "capture", 4),
            ("wrong rule", (5, "forward_hit"), "row", 10),
            ("no matching action", (4, "forward_hit"), "row", 127),
            ("translation absent without trap", (4, "hsa"), "dpm", 0),
            ("different ingress destination", (5, "hsa"), "dpm", 16),
        )
        for name, path, field, value in changes:
            data = fixture()
            obj = data
            if path:
                obj = data["samples"][path[0]]
                if len(path) == 2:
                    obj = obj[path[1]]
            obj[field] = value
            with self.subTest(name=name):
                self.assertEqual(classify(data)["status"], "inconclusive")

    def test_missing_reordered_or_malformed(self):
        baseline = fixture()
        for samples in (baseline["samples"][:-1], list(reversed(baseline["samples"])), None):
            data = copy.deepcopy(baseline)
            data["samples"] = samples
            self.assertEqual(classify(data)["status"], "inconclusive")
        for malformed in (None, [], {}, {"samples": "oops"}):
            self.assertEqual(classify(malformed)["status"], "inconclusive")

    def test_role_aliases(self):
        for field in ("slot", "forward_row"):
            data = fixture()
            data["services"]["unassigned"][field] = data["services"]["routed"][field]
            self.assertEqual(classify(data)["status"], "inconclusive")

    def test_no_physical_qualification(self):
        data = fixture()
        data["origin"] = "isolated-switch-user-hsb"
        self.assertFalse(classify(data)["physical_gpon_ingress_qualified"])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--example", action="store_true")
    args = parser.parse_args()
    if args.example:
        print(json.dumps(fixture(), indent=2))
    else:
        unittest.main(argv=[__file__])
