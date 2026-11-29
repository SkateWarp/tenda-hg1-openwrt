#!/usr/bin/env python3
"""Measure routed IPv4 TCP goodput from a LAN client to an iperf3 server."""
import argparse
import ipaddress
import json
from pathlib import Path
import shutil
import statistics
import subprocess


MODES = ("upload", "download", "bidir")


def from_result(data, mode, streams):
    if data.get("error"):
        raise ValueError(data["error"])
    info = data["start"]
    settings = info["test_start"]
    if (settings["protocol"] != "TCP" or settings["num_streams"] != streams
            or bool(settings["bidir"]) != (mode == "bidir")
            or bool(settings["reverse"]) != (mode == "download")
            or settings["target_bitrate"] != 0 or settings.get("fqrate", 0) != 0):
        raise ValueError("The measured test parameters disagree with the requested uncapped TCP mode")

    end = data["end"]
    peer = data.get("server_output_json")
    if not isinstance(peer, dict):
        raise ValueError("Start the iperf3 server with -J to retain its receiver intervals")
    directions = ("upload", "download") if mode == "bidir" else (mode,)
    result = {}
    for direction in directions:
        suffix = "_bidir_reverse" if mode == "bidir" and direction == "download" else ""
        received = end["sum_received" + suffix]
        if received["bytes"] <= 0 or received["seconds"] <= 0:
            raise ValueError("No data reached the receiver")
        endpoint = peer if direction == "upload" else data
        if endpoint["end"]["sum_received" + suffix]["bytes"] != received["bytes"]:
            raise ValueError("The receiver and client reports disagree on delivered bytes")
        receiver_windows = [interval["sum" + suffix] for interval in endpoint["intervals"]]
        rates = [window["bits_per_second"] / 1e6 for window in receiver_windows
                 if not window.get("omitted") and not window["sender"] and window["seconds"] >= 0.8]
        result[direction] = {
            "receiver_bytes": received["bytes"],
            "receiver_seconds": received["seconds"],
            "receiver_mbps": received["bits_per_second"] / 1e6,
            "receiver_full_intervals": len(rates),
            "minimum_interval_receiver_mbps": min(rates) if rates else None,
            "sender_retransmits": end["sum_sent" + suffix].get("retransmits"),
        }

    connections = info["connected"]
    peer_connections = peer["start"]["connected"]
    expected = streams * len(directions)
    if len(connections) != expected or len(peer_connections) != expected:
        raise ValueError("Endpoint connection counts disagree with the requested test")

    active = None
    if mode == "bidir":
        active = 0
        for item in data["intervals"]:
            first, reverse = item["sum"], item["sum_bidir_reverse"]
            if first.get("omitted") or reverse.get("omitted"):
                continue
            if (first["bytes"] and reverse["bytes"]
                    and min(first["end"], reverse["end"]) > max(first["start"], reverse["start"])):
                active += 1
        if active == 0:
            raise ValueError("No measured interval had traffic simultaneously in both directions")
    return {
        "directions": result,
        "connections": len(connections),
        "client_bound_addresses": sorted({conn["local_host"] for conn in connections}),
        "server_observed_addresses": sorted({conn["remote_host"] for conn in peer_connections}),
        "overlapping_active_intervals": active,
        "client_tcp_mss": info.get("tcp_mss_default"),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--server", required=True, type=ipaddress.IPv4Address)
    parser.add_argument("--bind", required=True, type=ipaddress.IPv4Address)
    parser.add_argument("--port", type=int, default=5201)
    parser.add_argument("--iperf", default="iperf3")
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--duration", type=int, default=15)
    parser.add_argument("--omit", type=int, default=3)
    parser.add_argument("--repeat", type=int, default=3)
    parser.add_argument("--streams", nargs="+", type=int, default=[1, 4])
    parser.add_argument("--modes", nargs="+", choices=MODES, default=MODES)
    opts = parser.parse_args()
    binary = shutil.which(opts.iperf)
    if (not binary or not 0 < opts.port <= 65535
            or min(opts.duration, opts.repeat, *opts.streams) < 1 or opts.omit < 0):
        parser.error("Use positive counts, a nonnegative warm-up and an executable iperf3")
    if len(set(opts.streams)) != len(opts.streams) or len(set(opts.modes)) != len(opts.modes):
        parser.error("Stream counts and modes must each be unique in a run")
    opts.output.mkdir(parents=True, exist_ok=False)
    summary = {
        "iperf": subprocess.check_output([binary, "--version"], text=True).splitlines()[0],
        "duration": opts.duration,
        "warmup_omitted": opts.omit,
        "repeat": opts.repeat,
        "streams_per_direction": opts.streams,
        "tcp_requested_bitrate": 0,
        "runs": [],
        "median_receiver_mbps": [],
    }

    def save():
        (opts.output / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")

    for mode in opts.modes:
        for streams in opts.streams:
            group = []
            for repeat in range(1, opts.repeat + 1):
                name = f"{mode}-p{streams}-{repeat}"
                args = [binary, "-4", "-B", str(opts.bind), "-c", str(opts.server),
                        "-p", str(opts.port), "-t", str(opts.duration), "-O", str(opts.omit),
                        "-P", str(streams), "-i", "1", "-b", "0", "--get-server-output", "-J"]
                if mode == "download":
                    args.append("-R")
                if mode == "bidir":
                    args.append("--bidir")
                proc = subprocess.run(args, text=True, capture_output=True,
                                      timeout=opts.duration + opts.omit + 40)
                (opts.output / (name + ".json")).write_text(proc.stdout)
                if proc.returncode:
                    raise RuntimeError(f"{name} failed with status {proc.returncode}; "
                                       f"see its JSON output. {proc.stderr.strip()}")
                run = from_result(json.loads(proc.stdout), mode, streams)
                run.update(mode=mode, streams=streams, repeat=repeat)
                summary["runs"].append(run)
                group.append(run)
                save()
                print(name, {k: round(v["receiver_mbps"], 2)
                             for k, v in run["directions"].items()}, flush=True)
            rates = {k: statistics.median(run["directions"][k]["receiver_mbps"] for run in group)
                     for k in group[0]["directions"]}
            summary["median_receiver_mbps"].append({"mode": mode, "streams": streams, **rates})
            save()


if __name__ == "__main__":
    main()
