#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
'''Check metadata-only samples against independently observed ordinary Ethernet shots.'''
import argparse
import json

def sample(raw):
    fields = [s.split('=', 1) for s in raw.split()]
    if any(len(f) != 2 or not f[1].isdecimal() for f in fields):
        raise ValueError('malformed sample')
    values = {k: int(v) for k, v in fields}
    if len(values) != len(fields):
        raise ValueError('duplicate field')
    return values

def assess(record):
    shots = record['shots']
    if type(record['isolated_link']) is not bool or not record['isolated_link']:
        raise ValueError('isolated link was not independently established')
    port = record['copper_port']
    if type(port) is not int or not 0 <= port <= 3:
        raise ValueError('missing verified copper port')
    if len(shots) < 3 or len(shots) > 8:
        raise ValueError('requires three to eight distinct single-frame shots')
    lengths = [s['ethernet_bytes_without_fcs'] for s in shots]
    if any(type(n) is not int or not 64 <= n <= 1500 for n in lengths):
        raise ValueError('invalid frame length')
    if len(set(lengths)) != len(lengths):
        raise ValueError('repeated stimulus is not a fresh marker')
    baseline = sample(record['baseline'])
    samples = [sample(s['sample']) for s in shots]
    for i, v in enumerate([baseline] + samples):
        if any(v.get(k) != good for k, good in dict(stable=1, source=0, command=0, mode=0).items()):
            raise ValueError('unstable data, user input, outstanding command, or non-continuous capture')
        if v.get('valid') not in ([0, 1] if i == 0 else [1]):
            raise ValueError('input is not valid')
    if baseline['valid'] and (baseline.get('input_len')==samples[0].get('input_len') or
                              baseline.get('result_len')==samples[0].get('result_len')):
        raise ValueError('first shot did not change both captured lengths')
    for s, v in zip(shots, samples):
        if type(s.get('observed_ingress_frames')) is not int or s['observed_ingress_frames'] != 1:
            raise ValueError('independent wire observer did not confirm exactly one input')
        if v.get('input_port') != port or v.get('result_port') != port:
            raise ValueError('captured ingress does not match the verified physical port')
    in_delta = {s['input_len']-n for n,s in zip(lengths,samples)}
    out_delta = {s['result_len']-n for n,s in zip(lengths,samples)}
    if len(in_delta)!=1 or len(out_delta)!=1 or not (in_delta | out_delta) <= {0,4}:
        raise ValueError('unqualified length adjustment or stale HSA')
    return dict(result='ordinary-copper-length-correlation', samples=len(samples),
                input_adjustment=in_delta.pop(), output_adjustment=out_delta.pop())

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('receipt')
    args=p.parse_args()
    try:
        with open(args.receipt) as f:
            result=assess(json.load(f))
    except (ValueError, TypeError, KeyError, OSError) as e:
        p.exit(2, f'inconclusive: {e}\n')
    print(json.dumps(result, sort_keys=True))
if __name__ == '__main__':
    main()
