"""Run Windows relay framing, job cleanup and adapter preview without opening Npcap."""
import argparse
import hashlib
import json
import subprocess
import uuid
from pathlib import Path


def run(args, expected=0):
    result = subprocess.run(args, capture_output=True, text=True, timeout=15)
    if result.returncode != expected:
        raise RuntimeError(f"Expected {expected}, got {result.returncode}: {result.stderr}")
    return result.stdout.strip()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for item in ("relay", "probe", "frames"):
        parser.add_argument(item, type=Path)
    parser.add_argument("--report", type=Path)
    args = parser.parse_args()
    relay, probe, frames = (str(p.resolve()) for p in (args.relay, args.probe, args.frames))
    # The probe permits --list and --preview only and rejects loaded capture libraries.
    command = [probe, "preview", relay]
    adapters = [str(uuid.UUID(row.split("\t")[0])) for row in run(command + ["--list"]).splitlines()]
    assert adapters
    for nic in adapters[:2]:
        result = run(command + ["--preview", "--nic", nic])
        assert result == f"adapter={nic} lan_vlan=3901 pppoe_vlan=3902 binary_stdio=true transmitted=0"
    run(command + ["--preview", "--nic", "not-a-guid"], 2)
    run(command + ["--preview", "--nic", str(uuid.UUID(int=0))], 2)
    run([relay], 2)
    assert run([frames]) == "13 checks passed; no capture libraries loaded"
    # Keep the writer open until the process exits to prove cancellation, not EOF.
    with subprocess.Popen([frames, "blocked-input"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, text=True) as worker:
        try:
            code = worker.wait(timeout=12)
        except subprocess.TimeoutExpired:
            worker.kill()
            worker.wait()
            raise
        text, error = worker.communicate()
        assert code == 0 and text.strip() == "4 checks passed; no capture libraries loaded", (code,text,error)
    report = dict(relay_sha256=hashlib.sha256(Path(relay).read_bytes()).hexdigest(),
                  ethernet_adapters_previewed=min(2,len(adapters)), usage_and_invalid_selector_checks=3,
                  frame_and_marker_checks=13, blocked_pipe_checks=4, capture_libs_loaded=False,
                  transmitted_frames=0)
    if args.report:
        args.report.write_text(json.dumps(report,indent=2)+"\n", encoding="utf-8")
    print(json.dumps(report))


if __name__ == "__main__":
    main()
