"""Record the selected copper bench adapter's physical link for the WSL controller."""
import json
import os
from pathlib import Path
import subprocess
import uuid


def main():
    selected = uuid.UUID(os.environ["HG1_BENCH_NIC"])
    fields = "Name,InterfaceDescription,InterfaceGuid,Status,LinkSpeed,FullDuplex,TransmitLinkSpeed,ReceiveLinkSpeed"
    cmd = "Get-NetAdapter -Physical | Select-Object " + fields + " | ConvertTo-Json -Compress"
    result = subprocess.run(["powershell.exe", "-NoProfile", "-NonInteractive", "-Command", cmd],
                            check=True, capture_output=True, timeout=15)
    adapters = json.loads(result.stdout.decode("utf-8-sig") or "[]")
    if isinstance(adapters, dict):
        adapters = [adapters]
    data = next((nic for nic in adapters if uuid.UUID(nic["InterfaceGuid"]) == selected), None)
    if data is None:
        raise SystemExit("Selected physical Ethernet adapter was not found")
    if (data["Status"] != "Up" or data["FullDuplex"] is not True or
            data["TransmitLinkSpeed"] != 10**9 or data["ReceiveLinkSpeed"] != 10**9):
        raise SystemExit("The selected adapter requires an active full-duplex gigabit link for this benchmark")
    del data["InterfaceGuid"]
    output = Path(__file__).resolve().parents[1] / "logs" / "physical-link.json"
    output.write_text(json.dumps(data, indent=2) + "\n")
    print(data)


if __name__ == "__main__":
    main()
