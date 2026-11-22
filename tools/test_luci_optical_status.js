// SPDX-License-Identifier: GPL-2.0-only
'use strict';

const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const test = require('node:test');

const source = fs.readFileSync(path.join(__dirname, '../packages/luci-app-hg1/htdocs/optics.js'), 'utf8');
const statusSource = source.slice(0, source.indexOf('return view.extend('));
const render = new Function('rpc', 'E', '_', statusSource + '\nreturn statusNode;')(
    { declare: () => () => {} },
    (tag, attrs, children) => ({ tag, attrs, children }),
    text => text
);

function statusRows(runtime, health = {}) {
    const table = render({ runtime, health }).children.find(child => child.tag === 'table');
    return Object.fromEntries(table.children.map(row => row.children.map(cell => cell.children)));
}

test('healthy startup has no fault, counter or retry details', () => {
    const rows = statusRows({ running: 1, error: 0, retry_error: 0, recovery: {
        state: 'idle', policy: 'automatic', first_error: 0, last_error: 0, last_result: 0,
        stop_error: 0, attempts: 0, successes: 0, auto_remaining: 2
    } });
    assert.equal(rows['Optical driver'], 'Running');
    assert.equal(rows.Recovery, 'Ready');
    assert.deepEqual(Object.keys(rows).filter(key => /error|fault|attempts|recoveries/i.test(key)), []);
});

test('MIPS timeout, secondary cold retry and automatic budget remain distinguishable', () => {
    const rows = statusRows({ running: 0, error: -145, retry_error: -140, recovery: {
        state: 'failed', policy: 'automatic', first_error: -145, last_error: -145,
        last_result: -5, stop_error: -16, attempts: 1, successes: 0, auto_remaining: 0
    } });
    assert.equal(rows['Optical driver'], 'ETIMEDOUT (-145)');
    assert.equal(rows['Cold restart error'], 'EREMOTEIO (-140)');
    assert.equal(rows.Recovery, 'Recovery failed');
    assert.equal(rows['Last recovery error'], 'EIO (-5)');
    assert.equal(rows['Optical shutdown error'], 'EBUSY (-16)');
    assert.equal(rows['Cold recovery attempts'], '1');
    assert.equal(rows['Automatic attempts remaining'], '0');
    assert.equal(rows['First recorded optical fault'], undefined);
    assert.equal(rows['Last recorded optical fault'], undefined);
});

test('a latched fault before any recovery has no recovery result', () => {
    const rows = statusRows({ running: 0, error: -110, recovery: {
        state: 'failed', policy: 'manual', allowed: 1, last_result: 0, attempts: 0, auto_remaining: 2
    } });
    assert.equal(rows['Optical driver'], '-110');
    assert.equal(rows.Recovery, 'Fault detected');
    assert.equal(rows['Last recovery error'], undefined);
    assert.equal(rows['Cold recovery attempts'], undefined);
    assert.equal(rows['Automatic attempts remaining'], undefined);
});

test('successful recovery keeps earlier fault history separate from current operation', () => {
    const rows = statusRows({ running: 1, error: 0, recovery: {
        state: 'recovered', first_error: -145, last_error: -5, last_result: 0, attempts: 2, successes: 1
    } });
    assert.equal(rows['Optical driver'], 'Running');
    assert.equal(rows.Recovery, 'Recovered');
    assert.equal(rows['First recorded optical fault'], 'ETIMEDOUT (-145)');
    assert.equal(rows['Last recorded optical fault'], 'EIO (-5)');
    assert.equal(rows['Successful recoveries'], '1');
    assert.equal(rows['Last recovery error'], undefined);
});

test('pending network reset is current and departures from O5 are historical', () => {
    const runtime = { running: 1, error: 0 };
    const healthy = statusRows(runtime, { onu_state: 5, nic_reset_pending: 0, o5_lost: 0 });
    assert.equal(healthy['Network interface reset'], undefined);
    assert.equal(healthy['Times the ONU left O5'], undefined);

    const resetting = statusRows(runtime, { onu_state: 1, nic_reset_pending: 1, o5_lost: 1 });
    assert.equal(resetting['Network interface reset'], 'Pending');
    assert.equal(resetting['Times the ONU left O5'], '1');

    const registered = statusRows(runtime, { onu_state: 5, nic_reset_pending: 0, o5_lost: 3 });
    assert.equal(registered['GPON state'], 'O5');
    assert.equal(registered['Network interface reset'], undefined);
    assert.equal(registered['Times the ONU left O5'], '3');
});

test('absent and older drivers show only fields they supply', () => {
    assert.equal(statusRows(null)['Optical driver'], 'Unavailable');
    const rows = statusRows({ running: 0, error: -22 });
    assert.equal(rows['Optical driver'], 'EINVAL (-22)');
    assert.equal(rows.Recovery, undefined);
});
