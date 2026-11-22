#!/usr/bin/env python3
"""Observe GPON activation over SSH. Connect the fibre after the observer is armed.

Run from a workstation with Paramiko installed and a previously verified host
key in known_hosts. The JSON records counters, sampled ONU states, driver state
transitions and local ME instance counts. A successful capture can remain in O1.
"""
import argparse
from contextlib import contextmanager
import getpass
import json
import os
from pathlib import Path
import re
import shlex
import socket
import sys
import threading
import time


# Reduce at source. No register dumps, payloads, ME attributes, subscriber or
# service identifiers cross SSH. These are the formats in the candidate driver.
HEALTH_AWK = """
$1 ~ /^(onu_state|los|o5_lost|driver_ready|activation_ready|init_error|nic_reset_pending|omci_fake_ok_replies):$/ && NF == 2 && $2 ~ /^-?[0-9]+$/ {
    sub(/:$/, "", $1); print $1, $2
}"""
TIMING_AWK = """
$1 ~ /^(o5_ms|omci_first_ms|data_ms)$/ && NF == 2 && $2 ~ /^[0-9]+$/ {print $1,$2}
$1 == "omci_turnaround_us" && $2 ~ /^n=[0-9]+$/ {sub(/^n=/,"",$2);print "reply_attempts",$2}"""
EVENT_AWK = r"""
/^\[ *[0-9]+\.[0-9]+\] luna-gpon: ONU state O[1-7] -> O[1-7]$/ {
    sub(/^\[ */, ""); sub(/\] luna-gpon: ONU state O/, " ");sub(/ -> O/, " ");
    print "transition", $1, $2, $3
}"""
CLASS_AWK = """
$1 == "ME" && $2 ~ /^[0-9]+$/ && $2 > 0 && $2 <= 65535 && $3 == "instance" && $4 ~ /^[0-9]+$/ {n[$2]++}
$1 == "#" && $2 ~ /^enumeration=(complete|incomplete|truncated)$/ {
    sub(/^enumeration=/,"",$2); print "enumeration", $2
    for (i=3;i<=NF;i++) if ($i ~ /^(instances|upload_rows_dropped|error)=[0-9]+$/) {
        split($i,a,"=");print a[1],a[2]
    }
}
END {for (c in n) print "class",c,n[c]}"""


def awk(program, path):
    return 'awk ' + shlex.quote(program) + ' ' + path


NET_KEYS = ('rx_packets', 'tx_packets', 'rx_bytes', 'tx_bytes')
HEALTH = {'onu_state', 'los', 'o5_lost', 'driver_ready', 'activation_ready', 'init_error',
          'nic_reset_pending', 'omci_fake_ok_replies'}
TIMING = {'reply_attempts', 'o5_ms', 'omci_first_ms', 'data_ms'}
METRICS = HEALTH | TIMING | set(NET_KEYS) | {'routes', 'installed_routes', 'event_ring'}
SAMPLE = '\n'.join([
    awk(HEALTH_AWK, '/proc/gpon_health') + ' || exit 1',
    'if test -r /proc/gpon_timing; then ' + awk(TIMING_AWK, '/proc/gpon_timing') + '; fi',
    'if test -r /proc/gpon_log; then ' + awk(EVENT_AWK, '/proc/gpon_log') +
    ' && echo event_ring 1; fi',
    """for k in rx_packets tx_packets rx_bytes tx_bytes; do
        if read -r n < /sys/class/net/gpon0/statistics/"$k"; then
            case "$n" in ''|*[!0-9]*) ;; *) echo "$k $n";; esac
        fi
    done""",
    # jsonfilter receives the policy privately. Installed is a direction bitmask.
    """if test -r /proc/gpon_services && command -v jsonfilter >/dev/null; then
        policy=$(cat /proc/gpon_services) || exit 1
        routes=$(printf '%s' "$policy" | jsonfilter -e '@.graph.routes') || exit 0
        case "$routes" in ''|*[!0-9]*) exit 0;; esac
        echo "routes $routes"
        printf '%s' "$policy" | jsonfilter -e '@.routes[*].installed' |
            awk -v expected="$routes" '$1 ~ /^[0-9]+$/ && NF==1 {seen++; if ($1>0)n++} END{if(seen==expected) print "installed_routes",n+0}'
    fi""",
])
MIB = 'set -o pipefail; omci-mib dump 2>/dev/null | ' + awk(CLASS_AWK, '')


def sample(text):
    values, events = {}, []
    for line in text.splitlines():
        parts = line.split()
        if len(parts) == 2 and parts[0] in METRICS and re.fullmatch(r'-?[0-9]{1,20}', parts[1]):
            key, value = parts[0], int(parts[1])
            if key in values or (key not in ('los', 'init_error') and value < 0):
                raise ValueError('malformed metric')
            values[key] = value
        else:
            match = re.fullmatch(r'transition ([0-9]{1,12})\.([0-9]{6}) ([1-7]) ([1-7])', line)
            if not match:
                raise ValueError('malformed observation')
            sec, us, before, after = map(int, match.groups())
            events.append((sec * 1_000_000 + us, before, after))
    if not HEALTH.issubset(values) or values['onu_state'] not in range(1, 8):
        raise ValueError('incomplete health sample')
    return values, events


def class_counts(status, text):
    counts, fields = {}, {}
    for line in text.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[0] == 'class' and all(re.fullmatch(r'[0-9]{1,8}', n) for n in parts[1:]):
            cls, count = map(int, parts[1:])
            if not 1 <= cls <= 65535 or not count or cls in counts:
                raise ValueError('invalid class count')
            counts[cls] = count
        elif len(parts) == 2 and parts[0] == 'enumeration' and parts[1] in ('complete', 'incomplete', 'truncated'):
            if 'enumeration' in fields:
                raise ValueError('duplicate footer')
            fields['enumeration'] = parts[1]
        elif (len(parts) == 2 and parts[0] in ('instances', 'upload_rows_dropped', 'error')
              and re.fullmatch(r'[0-9]{1,10}', parts[1]) and parts[0] not in fields):
            fields[parts[0]] = int(parts[1])
        else:
            raise ValueError('malformed class report')
    complete = (status == 0 and fields.get('enumeration') == 'complete'
                and fields.get('upload_rows_dropped') == 0 and bool(counts)
                and sum(counts.values()) == fields.get('instances'))
    return {
        'complete': complete,
        'enumeration': fields.get('enumeration', 'unavailable'),
        'instances_by_class': dict(sorted(counts.items())) if complete else {},
    }


class Observation:
    def __init__(self, hold, max_gap):
        self.hold, self.max_gap = hold, max_gap
        self.history, self.states, self.transitions = [], [], []
        self.seen = set()
        self.has_ring_baseline = False
        self.start_o5 = None
        self.longest = 0
        self.current = 0
        self.deltas, self.resets = {}, set()

    def add(self, now, values, ring):
        prior = self.history[-1] if self.history else None
        old = prior['metrics'] if prior else {}
        state = values['onu_state']
        if old.get('onu_state') != state:
            self.states.append({'s': now, 'state': state})
        new_events = sorted(set(ring) - self.seen) if self.has_ring_baseline else []
        if values.get('event_ring') == 1:
            self.seen.update(ring)
            self.has_ring_baseline = True
        for stamp, before, after in new_events:
            self.transitions.append({'seen_s': now, 'driver_us': stamp, 'from': before, 'to': after})
        valid_o5 = (state == 5 and values['los'] == 0 and values['driver_ready'] == 1
                    and values['activation_ready'] == 1 and values['init_error'] == 0
                    and values['nic_reset_pending'] == 0)
        if not valid_o5:
            self.start_o5 = None
        elif (self.start_o5 is None or now - prior['s'] > self.max_gap
              or old.get('o5_lost') != values['o5_lost']
              or any(before == 5 and after != 5 for _, before, after in new_events)):
            self.start_o5 = now
        self.current = round(now - self.start_o5, 3) if self.start_o5 is not None else 0
        self.longest = max(self.longest, self.current)
        for key in ('reply_attempts', 'omci_fake_ok_replies', 'o5_lost') + NET_KEYS:
            if key in old and key in values:
                change = values[key] - old[key]
                if change < 0:
                    self.resets.add(key)
                else:
                    self.deltas[key] = self.deltas.get(key, 0) + change
        self.history.append({'s': now, 'metrics': values})

    def report(self):
        states = {item['state'] for item in self.states}
        def increased(key):
            return self.deltas[key] > 0 if key in self.deltas else None

        install_marks = [s['metrics']['data_ms'] for s in self.history if 'data_ms' in s['metrics']]
        return {
            'samples': self.history,
            'sampled_states': self.states,
            'driver_transitions_since_baseline': self.transitions,
            'sampled_o1': 1 in states,
            'sampled_o5': 5 in states,
            'longest_observed_o5_s': self.longest,
            'final_observed_o5_s': self.current,
            'final_o5_sustained': self.current >= self.hold,
            'counter_increases': self.deltas,
            'counter_regressions': sorted(self.resets),
            'omci_reply_attempts_observed': increased('reply_attempts'),
            'data_gem_install_mark_observed': any(install_marks) if install_marks else None,
            'wan_netdev_downstream_frames_observed': increased('rx_packets'),
            'wan_netdev_upstream_submissions_observed': increased('tx_packets'),
            'individual_gem_packet_counters': 'unavailable',
            'olt_receipt': 'unmeasured',
        }


@contextmanager
def pinned_connection(args):
    import paramiko

    with paramiko.SSHClient() as client:
        if args.known_hosts:
            client.load_host_keys(str(args.known_hosts.expanduser()))
        else:
            client.load_system_host_keys()
            system_keys = Path('/etc/ssh/ssh_known_hosts')
            if system_keys.is_file():
                client.load_system_host_keys(str(system_keys))
        client.set_missing_host_key_policy(paramiko.RejectPolicy())
        password = getpass.getpass('SSH password: ') if args.ask_password else None
        source = (args.bind_address, 0) if args.bind_address else None
        with socket.create_connection((args.host, args.port), timeout=8, source_address=source) as sock:
            client.connect(args.host, port=args.port, username=args.user, sock=sock,
                           key_filename=[str(p.expanduser()) for p in args.identity_file],
                           password=password, allow_agent=True, look_for_keys=True,
                           timeout=8, banner_timeout=8, auth_timeout=10)
            yield client


def run(client, command, timeout=18):
    """Read one reduced response. Bound bytes and elapsed time, including the exec acknowledgement."""
    limit = 256 * 1024
    deadline = time.monotonic() + timeout
    with client.get_transport().open_session(timeout=timeout) as channel:
        timer = threading.Timer(max(0, deadline - time.monotonic()), channel.close)
        timer.daemon = True
        timer.start()
        try:
            # Filtering happens in the remote shell. Suppress auxiliary diagnostics
            # so they cannot reveal values through SSH's separate stderr stream.
            channel.exec_command('(\n' + command + '\n) 2>/dev/null')
            channel.shutdown_write()
            data = bytearray()
            while time.monotonic() < deadline:
                if channel.recv_ready():
                    block = channel.recv(min(8192, limit + 1 - len(data)))
                    data.extend(block)
                    if len(data) > limit:
                        raise ValueError('oversized observation')
                elif channel.exit_status_ready() and (channel.eof_received or channel.closed):
                    return channel.recv_exit_status(), data.decode('ascii')
                else:
                    time.sleep(0.02)
            raise TimeoutError('observation timed out')
        finally:
            timer.cancel()


def observe(args, result):
    observation = Observation(args.hold, max(3, args.interval * 2.5))
    try:
        with pinned_connection(args) as client:
            # One SSH transport throughout; a disconnect terminates this window.
            start = time.monotonic()
            while True:
                status, text = run(client, SAMPLE)
                if status != 0:
                    raise RuntimeError('optical health source unavailable')
                values, ring = sample(text)
                when = round(time.monotonic()-start, 3)
                observation.add(when, values, ring)
                if len(observation.history) == 1:
                    result['mib_before'] = class_counts(*run(client, MIB, 65))
                    print('Observer armed. The first sample and class inventory have been read.', flush=True)
                if when >= args.duration:
                    break
                time.sleep(min(args.interval,max(0,start+args.duration-time.monotonic())))
            result['mib_after'] = class_counts(*run(client, MIB, 65))
            result['capture'] = 'completed'
    finally:
        result.update(observation.report())


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--host', required=True, help='Host name or address in the trusted known_hosts file')
    p.add_argument('--port', type=int, default=22)
    p.add_argument('--user', default='root')
    p.add_argument('--known-hosts', type=Path, help='Use only this known_hosts file (default: user and system trust stores)')
    p.add_argument('--identity-file', '-i', type=Path, default=[], action='append',
                   help='SSH private key; standard keys and the SSH agent are also tried')
    p.add_argument('--ask-password', action='store_true', help='Prompt for an SSH password')
    p.add_argument('--bind-address', help='Local source address for the management connection')
    p.add_argument('--output', required=True, type=Path, help='New private JSON file on the workstation')
    p.add_argument('--duration', type=int, default=240, help='Observation seconds, 10..1800')
    p.add_argument('--hold', type=int, default=60, help='Required consecutive O5 seconds')
    p.add_argument('--interval', type=float, default=2, help='Sampling interval, 1..10 seconds')
    a=p.parse_args()
    if not 1 <= a.port <= 65535:
        p.error('invalid SSH port')
    if not (10<=a.duration<=1800 and 1<=a.interval<=10 and 1<=a.hold<=a.duration):
        p.error('invalid observation window, interval or O5 threshold')
    os.umask(0o077)
    result={'capture':'interrupted','duration_requested_s':a.duration,'interval_s':a.interval,'o5_threshold_s':a.hold}
    with a.output.open('x') as dest:
        try:
            observe(a,result)
        except (Exception,KeyboardInterrupt) as e:
            result['interruption_type']=type(e).__name__
        json.dump(result,dest,indent=2)
        dest.write('\n')
    if 'interruption_type' in result:
        print('Observation interrupted (%s).' % result['interruption_type'], file=sys.stderr)
    else:
        print('Observation completed.')
    return 0 if result['capture']=='completed' else 1


if __name__=='__main__':
    raise SystemExit(main())
