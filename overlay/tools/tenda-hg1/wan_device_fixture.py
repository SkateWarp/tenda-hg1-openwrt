"""Run the packaged WAN device reader with the host ucode and a fixture UCI cursor."""
import os
from pathlib import Path
import shlex


def wan_reader(directory, source_root):
    policy = source_root / 'package/utils/tenda-hg1-port-policy/files'
    reader = policy / 'hg1-wan-device.uc'
    ucode = source_root / 'staging_dir/hostpkg/bin/ucode'
    (directory / 'hg1_network.uc').symlink_to(policy / 'hg1_network.uc')
    (directory / 'uci.uc').write_text("""import { readfile } from 'fs';
export function cursor() {
    let db = json(readfile(getenv('HG1_WAN_FIXTURE') || (getenv('POLICY_FIXTURE') + '/state.json'))).uci;
    let sections = {};
    for (let key, value in db) {
        let parts = split(key, '.');
        if (parts[0] != 'network') continue;
        let s = sections[parts[1]] ??= { '.name': parts[1] };
        s[parts[2] || '.type'] = value;
    }
    return {
        get: (p, s, k) => db[join('.', [p, s, k])],
        get_all: (p, s) => p == 'network' ? sections[s] : null,
        foreach: (p, t, cb) => { for (let key, s in sections) if (s['.type'] == t) cb(s); }
    };
}
""")
    command = directory / 'wan-device'
    command.write_text('#!/bin/sh\nexec ' + ' '.join(map(shlex.quote, map(os.fspath, (
        ucode, '-L', directory / '*.uc', reader)))) + ' "$@"\n')
    command.chmod(0o755)
    return command
