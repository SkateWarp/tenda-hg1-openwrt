from pathlib import Path
import subprocess, sys, resource, json, hashlib

resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
B = Path('/home/anyelo/hg1-flash-preflight-20261114/l34-session-validation/timeout-investigation/mib-cli-firmware')
L = Path('/home/anyelo/hg1-aes-rekey-recovery-20261116')
E = Path('/mnt/e/ONT/hg1-aes-rekey-recovery-20261116')
G = B / 'target/linux/gpon-common/files-6.18/drivers/net/gpon'
sys.path.insert(0, str(B / 'tools/tenda-hg1'))
import test_aes_key_lifecycle as test

def poll_function(source):
    start = source.index('int gpon_ploam_poll_keys(struct gpon_ploam *o)\n{')
    end = source.index('\n}\n', start) + 3
    return source[start:end]

old_source = (L / 'baseline/gpon_ploam.c').read_text()
manifest = json.loads(Path('/mnt/e/ONT/hg1-aes-offload-fence-20261116/candidate-artifacts/build-manifest.json').read_text())
expected = next(v['sha256'] for v in manifest['sources'] if v['path'].endswith('/gpon_ploam.c'))
assert hashlib.sha256(old_source.encode()).hexdigest() == expected
old_poll = poll_function(old_source)
original_run = subprocess.run
results = []

class Finished(BaseException):
    pass

def intercept(args, **kwargs):
    if args[0] == 'cc':
        tmp = Path(args[args.index('-o') + 1]).parent
        fixture = B / 'tools/tenda-hg1/aes_key_lifecycle_test.c'
        body = fixture.read_text()
        # Both controls run the same completed-report scenario first. An old
        # poll skips this recovery entirely because no wire report is pending.
        body = body.replace('for(unsigned budget=0;budget<=6;budget++)for(int word=0;word<8;word++)',
                            'for(unsigned budget=6;budget<=6;budget++)for(int word=0;word<8;word++)')
        assert body != fixture.read_text()
        body = body[:body.index('int main(void)')] + 'int main(void) { same_generation_recovery(); return 0; }\n'
        f = tmp / 'core_control.c'
        f.write_text(body)
        core = (G / 'gpon_ploam.c').read_text()
        for name, source, fails in [('positive', core, False),
                                    ('predecessor', core.replace(poll_function(core), old_poll), True)]:
            c = tmp / ('core_' + name + '.c')
            binary = tmp / name
            c.write_text(source)
            command = [str(f) if a == str(fixture) else str(c) if a == str(G / 'gpon_ploam.c') else a for a in args]
            command[-1] = str(binary)
            command.insert(1, '-Wno-unused-function')
            original_run(command, check=True, capture_output=True)
            r = original_run([str(binary)], capture_output=True, timeout=45)
            (E / ('core-control-' + name + '.log')).write_bytes(r.stdout + r.stderr)
            if fails:
                assert r.returncode == -6 and b'onu.aes_switch_time==0xffffffffu' in r.stderr, r.stderr.decode()
            else:
                assert r.returncode == 0, r.stderr.decode()
            results.append({'control': name, 'returncode': r.returncode,
                            'production_poll_sha256': hashlib.sha256(poll_function(source).encode()).hexdigest()})
        raise Finished()
    return original_run(args, **kwargs)

subprocess.run = intercept
try:
    try:
        test.AesKeyLifecycleTests().test_wire_exchange_register_faults_and_retry()
    except Finished:
        pass
finally:
    subprocess.run = original_run
assert len(results) == 2
report = {'status': 'PASS', 'baseline_source': 'b966eaf3464a69dc4e485db2997f3f6ac05f5c92',
          'baseline_matches_compiled_manifest': True, 'controls': results,
          'scope': 'Native ASan/UBSan. The prior production poll ignores a same-generation recovery after the wire report completed and leaves the old comparator token intact. Both controls use the same current register boundary. No physical AES execution. Core dumps disabled.'}
(E / 'negative-core-control.json').write_text(json.dumps(report, indent=2) + '\n')
print(json.dumps(report, indent=2))
