#!/usr/bin/env python3
"""Classify isolated switch-header-stamp observations. Reads one local JSON file."""
import argparse
import hashlib
import json
import re
from pathlib import Path


# Interleave successful controls with both kinds of excluded input.
SEQUENCE = (
    ("reference", "routed"), ("reference", "foreign"), ("reference", "unassigned"),
    ("guarded", "routed"), ("guarded", "foreign"), ("guarded", "unassigned"),
    ("guarded", "routed"),
)
NO_FORWARD_ROW = 0x7f
CPU_MASK = 1 << 3
PON_PORT = 2


class MissingEvidence(Exception):
    pass


def require(ok, message):
    if not ok:
        raise MissingEvidence(message)


def integer(value, low, high):
    return type(value) is int and low <= value <= high


def digest_string(value):
    return isinstance(value, str) and bool(re.fullmatch("[0-9a-f]{64}", value))


def evaluate(data):
    samples = data["samples"]
    origin = data["origin"]
    require(origin in ("generated-fixture", "isolated-switch-user-hsb"),
            "Only generated fixtures and isolated switch ALE stamps are supported")
    require(data["schema"] == "hg1-switch-isolation-v1", "Unknown observation schema")
    require(data["exclusive_window"] is True, "Uncorrelated traffic may have refreshed a latch")
    packet, target = data["input_digest"], data["translated_endpoint_digest"]
    require(digest_string(packet) and digest_string(target), "Missing synthetic packet or translation fingerprint")
    require(integer(data["lan_port"], 0, 1), "Expected one copper egress")
    lan_mask = 1 << data["lan_port"]
    service = data["services"]
    require(set(service) == {"routed", "foreign", "unassigned"}, "Expected three service roles")
    slots = [s["slot"] for s in service.values()]
    rows = [s["forward_row"] for s in service.values()]
    require(all(integer(v, 0, 63) for v in slots) and len(set(slots)) == 3,
            "Expected distinct RTL9602C downstream service slots")
    require(all(integer(v, 0, NO_FORWARD_ROW - 1) for v in rows) and len(set(rows)) == 3,
            "Expected distinct test-owned forwarding action rows")
    require([(s["phase"], s["service"]) for s in samples] == list(SEQUENCE),
            "Missing, reordered or unbracketed control")
    policies = data["policies"]
    require(all(digest_string(policies[p]) for p in ("reference", "guarded"))
            and policies["reference"] != policies["guarded"], "Missing distinct policy readbacks")
    previous = -1
    contradictions = []
    for sample in samples:
        phase, role = sample["phase"], sample["service"]
        label = f"{phase}/{role}"
        number = sample["capture"]
        require(integer(number, 0, 0xffffffff) and number > previous, f"{label}: stale capture sequence")
        previous = number
        hsb, hsa, acl = sample["hsb"], sample["hsa"], sample["forward_hit"]
        require(sample["policy_before"] == sample["policy_after"] == policies[phase],
                f"{label}: rule or table state changed")
        require(sample["readback_ok"] is True and sample["fresh_completion"] is True,
                f"{label}: no verified selector and fresh capture")
        require(all(obj["capture"] == number and type(obj["capture"]) is int for obj in (hsb, hsa, acl)),
                f"{label}: observations belong to different captures")
        require(hsb["source"] == "switch-user-hsb" and hsa["source"] == "switch-hsa"
                and acl["source"] == "switch-ingress-forward-hit", f"{label}: missing switch observations")
        require(hsb["input_digest"] == packet and type(hsb["spa"]) is int and hsb["spa"] == PON_PORT
                and type(hsb["pon_idx"]) is int and hsb["pon_idx"] == service[role]["slot"],
                f"{label}: wrong packet, port or downstream service index")
        require(type(hsa["translated"]) is bool and integer(hsa["dpm"], 0, 0xffff)
                and integer(acl["row"], 0, NO_FORWARD_ROW), f"{label}: invalid stamp fields")
        if phase == "reference" or role == "routed":
            expected_row = NO_FORWARD_ROW if phase == "reference" else service[role]["forward_row"]
            require(acl["row"] == expected_row and hsa["dpm"] == lan_mask and hsa["translated"]
                    and hsa["endpoint_digest"] == target, f"{label}: positive translation control failed")
        else:
            if hsa["translated"] or hsa["dpm"] & 0x3:
                contradictions.append(label)
            else:
                require(acl["row"] == service[role]["forward_row"] and hsa["dpm"] == CPU_MASK,
                        f"{label}: absent translation lacks the expected ingress trap evidence")
    if contradictions:
        return "counterexample", "Excluded service translated or reached the copper port: " + ", ".join(contradictions)
    return "observed", "Both excluded slots trapped without a translation indication between successful routed controls"


def classify(data):
    try:
        result, reason = evaluate(data)
    except (MissingEvidence, KeyError, TypeError, AttributeError) as error:
        result, reason = "inconclusive", str(error)
    scope = data.get("origin", "unknown") if isinstance(data, dict) else "unknown"
    return {"status": result, "scope": scope, "reason": reason,
            "physical_gpon_ingress_qualified": False}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("observations", type=Path)
    args = parser.parse_args()
    try:
        raw = args.observations.read_bytes()
        report = classify(json.loads(raw))
        report["input_sha256"] = hashlib.sha256(raw).hexdigest()
    except (OSError, ValueError) as error:
        parser.exit(2, f"Cannot read observations: {error}\n")
    print(json.dumps(report, indent=2))
    return {"observed": 0, "counterexample": 1, "inconclusive": 2}[report["status"]]


if __name__ == "__main__":
    raise SystemExit(main())
