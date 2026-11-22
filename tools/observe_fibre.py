#!/usr/bin/env python3
"""Observe GPON activation over SSH. Use --first-fibre before moving a live link.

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
$1 ~ /^(onu_state|los|o5_lost|driver_ready|activation_ready|init_error|nic_reset_pending|omci_fake_ok_replies|optical_init_errno|loss_gate_fault|loss_tx_inhibit|hg1_identity_staged):$/ && NF == 2 && $2 ~ /^-?[0-9]+$/ {
    sub(/:$/, "", $1); print $1, $2
}"""
# The pending enable/disable record also contains the subscriber serial.
# Emit only the transaction state when the proc format is recognized.
DIS_AWK = """
$1 ~ /^[1-9][0-9]*$/ && length($1) <= 10 {
    if (NF == 2 && ($2 == "idle" || $2 == "restore"))
        print "dis_journal_idle", ($2 == "idle" ? 1 : 0);
    else if (NF == 4 && $2 ~ /^[1-9][0-9]*$/ && length($2) <= 10 &&
             ($3 == "enable" || $3 == "disable") && $4 ~ /^[0-9a-fA-F]+$/ && length($4) == 16)
        print "dis_journal_idle", 0;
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


# Run on the router. The full service graph includes operator-assigned identifiers.
POLICY_UC = r"""
function integer_in(value, low, high) {
    return type(value) == 'int' && value >= low && value <= high;
}
function metric(name, value) { printf('%s %d\n', name, value); }
function summarize(p) {
    if (type(p) != 'object' || p.schema !== 1 || type(p.available) != 'bool' ||
        type(p.compiled) != 'bool' || !integer_in(p.error, -4095, 0)) return;
    metric('policy_available', p.available);
    metric('policy_compiled', p.compiled);
    metric('policy_error', p.error);
    if (!p.available || !p.compiled || p.error != 0) return;

    let graph = p.graph, masks = [0, 0, 0, 0], partial = 0, restricted = 0, locked = 0;
    if (type(graph) != 'object' || type(p.routes) != 'array' ||
        !integer_in(graph.routes, 0, 64) || length(p.routes) != graph.routes ||
        type(p.packet_engine_active) != 'bool') return;
    let counts = ['interworking_points', 'unresolved', 'unsupported', 'conflicts', 'locked'];
    for (let key in counts)
        if (!integer_in(graph[key], 0, 65535)) return;
    for (let row in p.routes) {
        if (type(row) != 'object' || !integer_in(row.direction, 1, 3) ||
            !integer_in(row.installed, 0, 3) || (row.installed & ~row.direction) ||
            !integer_in(row.blocked, 0, 255) || !integer_in(row.flags, 0, 255)) return;
        masks[row.installed]++;
        if (row.installed && row.installed != row.direction) partial++;
        if (row.blocked) restricted++;
        if (row.flags & 8) locked++;
    }
    let installed = graph.routes - masks[0];
    if (p.packet_engine_active !== (installed > 0) || graph.locked != locked) return;
    for (let key in counts) metric('graph_' + key, graph[key]);
    metric('routes', graph.routes);
    metric('installed_routes', installed);
    metric('installed_upstream_only', masks[1]);
    metric('installed_downstream_only', masks[2]);
    metric('installed_bidirectional', masks[3]);
    metric('partially_installed_routes', partial);
    metric('treatment_restricted_routes', restricted);
}
let text = require('fs').readfile('/proc/gpon_services', 131073);
if (text != null && length(text) <= 131072) {
    try { summarize(json(text)); } catch (e) { /* Optional diagnostic unavailable. */ }
}
"""
POLICY_METRICS = {
    'policy_available', 'policy_compiled', 'policy_error', 'graph_interworking_points',
    'graph_unresolved', 'graph_unsupported', 'graph_conflicts', 'graph_locked', 'routes',
    'installed_routes', 'installed_upstream_only', 'installed_downstream_only',
    'installed_bidirectional', 'partially_installed_routes', 'treatment_restricted_routes',
}

NET_KEYS = ('rx_packets', 'tx_packets', 'rx_bytes', 'tx_bytes')
HEALTH = {'onu_state', 'los', 'o5_lost', 'driver_ready', 'activation_ready', 'init_error',
          'nic_reset_pending', 'omci_fake_ok_replies'}
TIMING = {'reply_attempts', 'o5_ms', 'omci_first_ms', 'data_ms'}
OPTICAL_GATES = ('optical_init_errno', 'loss_gate_fault', 'loss_tx_inhibit')
EXTRA_HEALTH = {*OPTICAL_GATES, 'hg1_identity_staged', 'omci_fake_ok_enabled', 'dis_journal_idle'}
BOOLEAN_HEALTH = EXTRA_HEALTH - {'optical_init_errno'}
SIGNED_METRICS = {'los', 'init_error', 'optical_init_errno', 'policy_error'}
METRICS = HEALTH | EXTRA_HEALTH | TIMING | set(NET_KEYS) | POLICY_METRICS | {'event_ring'}

FIRST_FIBRE_BASELINE = {
    'onu_state': 1,
    'los': 1,
    'driver_ready': 1,
    'activation_ready': 1,
    'hg1_identity_staged': 1,
    'init_error': 0,
    'optical_init_errno': 0,
    'nic_reset_pending': 0,
    'loss_gate_fault': 0,
    'loss_tx_inhibit': 1,
    'omci_fake_ok_enabled': 0,
    'dis_journal_idle': 1,
}

SAMPLE = '\n'.join([
    awk(HEALTH_AWK, '/proc/gpon_health') + ' || exit 1',
    """fake_ok=/sys/module/luna_gpon/parameters/onu_fake_ok
    if test -r "$fake_ok" && read -r mode < "$fake_ok"; then
        case "$mode" in
            0|N) echo 'omci_fake_ok_enabled 0' ;;
            1|Y) echo 'omci_fake_ok_enabled 1' ;;
        esac
    fi""",
    'if test -r /proc/gpon_dis_state; then ' +
    awk(DIS_AWK, '/proc/gpon_dis_state') + '; fi',
    'if test -r /proc/gpon_timing; then ' + awk(TIMING_AWK, '/proc/gpon_timing') + '; fi',
    'if test -r /proc/gpon_log; then ' + awk(EVENT_AWK, '/proc/gpon_log') +
    ' && echo event_ring 1; fi',
    """for k in rx_packets tx_packets rx_bytes tx_bytes; do
        if read -r n < /sys/class/net/gpon0/statistics/"$k"; then
            case "$n" in ''|*[!0-9]*) ;; *) echo "$k $n";; esac
        fi
    done""",
    'if test -r /proc/gpon_services && command -v ucode >/dev/null; then ' +
    'ucode -e ' + shlex.quote(POLICY_UC) + ' || :; fi',
])
MIB = 'set -o pipefail; omci-mib dump 2>/dev/null | ' + awk(CLASS_AWK, '')


def sample(text):
    values, events = {}, []
    for line in text.splitlines():
        parts = line.split()
        if len(parts) == 2 and parts[0] in METRICS and re.fullmatch(r'-?[0-9]{1,20}', parts[1]):
            key, value = parts[0], int(parts[1])
            if (key in values or (key not in SIGNED_METRICS and value < 0)
                    or (key in BOOLEAN_HEALTH and value not in (0, 1))):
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


def service_policy_summary(metrics):
    if metrics.get('policy_available') == 0:
        status = 'model_unavailable'
    elif metrics.get('policy_available') == 1 and (
            metrics.get('policy_compiled') == 0 or metrics.get('policy_error', 0) != 0):
        status = 'compilation_failed'
    elif metrics.get('routes') == 0:
        issues = ('graph_interworking_points', 'graph_unresolved', 'graph_unsupported',
                  'graph_conflicts')
        status = 'no_resolved_routes' if any(metrics.get(key) for key in issues) else 'empty'
    elif metrics.get('installed_routes') == 0:
        status = 'no_installed_directions'
    elif metrics.get('installed_routes', 0) > 0:
        status = 'installed_directions_present'
    else:
        status = 'unknown'
    return {'status': status, **{key: metrics[key] for key in sorted(POLICY_METRICS)
                                 if key in metrics}}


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


def first_fibre_readiness(metrics):
    missing = sorted(FIRST_FIBRE_BASELINE.keys() - metrics.keys())
    unexpected = {
        name: {'expected': expected, 'observed': metrics[name]}
        for name, expected in FIRST_FIBRE_BASELINE.items()
        if name in metrics and metrics[name] != expected
    }
    return {'ready': not missing and not unexpected,
            'missing': missing, 'unexpected': unexpected}


class Observation:
    def __init__(self, hold, max_gap, *, require_gate_health=False):
        self.hold, self.max_gap = hold, max_gap
        self.require_gate_health = require_gate_health
        self.history, self.states, self.transitions = [], [], []
        self.seen = set()
        self.has_ring_baseline = False
        self.start_o5 = None
        self.longest = 0
        self.current = 0
        self.deltas, self.resets = {}, set()
        self.counter_values, self.boot_marks = {}, {}
        self.lifetime_changes = 0

    def add(self, now, values, ring, started=None):
        # Health, ring and counters are read sequentially. The state was sampled
        # somewhere between dispatch and receipt of this one command.
        if started is None:
            started = now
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
        unreported_gate = None if self.require_gate_health else 0
        valid_o5 = (state == 5 and values['los'] == 0 and values['driver_ready'] == 1
                    and values['activation_ready'] == 1 and values['init_error'] == 0
                    and values['nic_reset_pending'] == 0
                    and all(values.get(key, unreported_gate) == 0 for key in OPTICAL_GATES))
        # The driver records each of these once per initialization. A changed
        # nonzero mark proves a new lifetime even when both loss counts are zero.
        marks = {key: values[key] for key in ('o5_ms', 'omci_first_ms', 'data_ms')
                 if key in values}
        new_lifetime = any(self.boot_marks.get(key) and self.boot_marks[key] != value
                           for key, value in marks.items())
        if new_lifetime:
            self.lifetime_changes += 1
            self.boot_marks.clear()
            self.resets.update(key for key, value in self.counter_values.items()
                               if key in values and values[key] < value)
            self.counter_values.clear()
        self.boot_marks.update(marks)
        if not valid_o5:
            self.start_o5 = None
        elif (self.start_o5 is None or new_lifetime or now - prior['started_s'] > self.max_gap
              or old.get('o5_lost') != values['o5_lost']
              or any(before == 5 and after != 5 for _, before, after in new_events)):
            self.start_o5 = now
        self.current = max(0, started - self.start_o5) if self.start_o5 is not None else 0
        self.longest = max(self.longest, self.current)
        for key in ('reply_attempts', 'omci_fake_ok_replies', 'o5_lost') + NET_KEYS:
            if key not in values:
                continue
            if key in self.counter_values:
                change = values[key] - self.counter_values[key]
                if change < 0:
                    self.resets.add(key)
                else:
                    self.deltas[key] = self.deltas.get(key, 0) + change
            self.counter_values[key] = values[key]
        self.history.append({'s': now, 'started_s': started, 'metrics': values})

    def report(self, endpoint_covered=True):
        states = {item['state'] for item in self.states}
        def increased(key):
            if self.deltas.get(key, 0) > 0:
                return True
            if key not in self.deltas or key in self.resets or self.lifetime_changes:
                return None
            if any(key not in row['metrics'] for row in self.history):
                return None
            return False

        marks = [row['metrics'].get('data_ms') for row in self.history]
        baseline_mark = marks[0] if marks else None
        # data_ms records only the first install since driver initialization.
        # A pre-existing nonzero value cannot indicate a new installation.
        known = [value for value in marks if value is not None]
        if any(b > 0 and a != b for a, b in zip(known, known[1:])):
            new_install = True
        elif len(marks) >= 2 and all(value == 0 for value in marks):
            new_install = False
        else:
            new_install = None
        last_sustained = self.current >= self.hold if self.history else None
        fake_ok_modes = {row['metrics'].get('omci_fake_ok_enabled') for row in self.history}
        if 1 in fake_ok_modes:
            fake_ok_disabled = False
        elif fake_ok_modes == {0}:
            fake_ok_disabled = True
        else:
            fake_ok_disabled = None
        return {
            'samples': self.history,
            'last_sample_s': self.history[-1]['s'] if self.history else None,
            'last_sample_service_policy': service_policy_summary(self.history[-1]['metrics'] if self.history else {}),
            'sampled_states': self.states,
            'driver_transitions_since_baseline': self.transitions,
            'sampled_o1': 1 in states if states else None,
            'sampled_o5': 5 in states if states else None,
            'longest_observed_o5_s': self.longest if self.history else None,
            'last_observed_o5_s': self.current if self.history else None,
            'last_observed_o5_sustained': last_sustained,
            'final_observed_o5_s': self.current if self.history and endpoint_covered else None,
            'final_o5_sustained': last_sustained if endpoint_covered else None,
            'driver_lifetime_changes_observed': self.lifetime_changes if self.history else None,
            'counter_increases': self.deltas,
            'counter_regressions': sorted(self.resets),
            'omci_reply_attempts_observed': increased('reply_attempts'),
            'omci_fake_ok_disabled_at_all_samples': fake_ok_disabled,
            'omci_fake_ok_replies_observed': increased('omci_fake_ok_replies'),
            'data_gem_install_mark_at_baseline': bool(baseline_mark) if baseline_mark is not None else None,
            'data_gem_install_mark_observed': new_install,
            'wan_netdev_downstream_frames_observed': increased('rx_packets'),
            'wan_netdev_upstream_submissions_observed': increased('tx_packets'),
            'individual_gem_packet_counters': 'unavailable',
            'olt_receipt': 'unmeasured',
            'omci_interoperability': 'unmeasured',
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
        expired = threading.Event()

        def expire():
            expired.set()
            channel.close()

        timer = threading.Timer(max(0, deadline - time.monotonic()), expire)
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
                    status = channel.recv_exit_status()
                    if expired.is_set():
                        raise TimeoutError('observation timed out')
                    return status, data.decode('ascii')
                else:
                    time.sleep(0.02)
            raise TimeoutError('observation timed out')
        except Exception as error:
            # Paramiko can raise a channel error instead of TimeoutError when
            # our timer closes it during exec acknowledgement.
            if expired.is_set() and not isinstance(error, TimeoutError):
                raise TimeoutError('observation timed out') from error
            raise
        finally:
            timer.cancel()


def observe(args, result):
    max_gap = max(3, args.interval * 2.5)
    first_fibre = getattr(args, 'first_fibre', False)
    observation = Observation(args.hold, max_gap, require_gate_health=first_fibre)
    start = None
    window_complete = False
    endpoint_covered = None
    phase = 'connect'
    try:
        with pinned_connection(args) as client:
            phase = 'mib_before'
            result['mib_before'] = class_counts(*run(client, MIB, 65))
            phase = 'baseline'
            status, text = run(client, SAMPLE)
            if status != 0:
                raise RuntimeError('optical health source unavailable')
            values, ring = sample(text)
            start = time.monotonic()
            deadline = start + args.duration
            observation.add(0, values, ring)
            if first_fibre:
                phase = 'first_fibre_baseline'
                result['first_fibre_readiness'] = first_fibre_readiness(values)
                if not result['first_fibre_readiness']['ready']:
                    raise RuntimeError('first-fibre baseline checks failed')
                print('Observer armed. First-fibre baseline checks passed.', flush=True)
            else:
                print('Observer running. The first sample and class inventory have been read.', flush=True)
            phase = 'window'
            next_sample = start + args.interval
            while True:
                time.sleep(max(0, min(deadline, next_sample) - time.monotonic()))
                dispatched = time.monotonic()
                remaining = deadline - dispatched
                if remaining <= 0:
                    break
                try:
                    status, text = run(client, SAMPLE, min(18, remaining))
                except TimeoutError:
                    if remaining <= 18 and time.monotonic() >= deadline:
                        break  # Partial reply at the window deadline.
                    raise
                received = time.monotonic()
                if status != 0:
                    raise RuntimeError('optical health source unavailable')
                if received > deadline:
                    break  # The final reply can include events after the window.
                values, ring = sample(text)
                observation.add(received - start, values, ring, dispatched - start)
                next_sample = dispatched + args.interval
            window_complete = True
            endpoint_gap = args.duration - observation.history[-1]['started_s']
            result['endpoint_gap_s'] = round(endpoint_gap, 3)
            endpoint_covered = len(observation.history) > 1 and endpoint_gap <= args.interval
            phase = 'mib_after'
            result['mib_after'] = class_counts(*run(client, MIB, 65))
            phase = 'close'
        result['capture'] = 'completed'
    except (Exception, KeyboardInterrupt):
        result['capture'] = 'interrupted'
        result['interruption_phase'] = phase
        result['interruption_elapsed_s'] = (round(time.monotonic() - start, 3)
                                            if start is not None else None)
        raise
    finally:
        result['window_completed'] = window_complete
        result['endpoint_covered'] = endpoint_covered
        result['endpoint_tolerance_s'] = args.interval
        result.setdefault('endpoint_gap_s', None)
        result.update(observation.report(endpoint_covered is True))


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
    p.add_argument('--first-fibre', action='store_true',
                   help='Check the disconnected optical state and effective strict OMCI mode before arming')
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
    if result.get('first_fibre_readiness', {}).get('ready') is False:
        print('First-fibre checks failed. The report lists missing or unexpected readings.', file=sys.stderr)
    elif 'interruption_type' in result:
        print('Observation interrupted (%s).' % result['interruption_type'], file=sys.stderr)
    else:
        print('Observation completed.')
    return 0 if result['capture']=='completed' else 1


if __name__=='__main__':
    raise SystemExit(main())
