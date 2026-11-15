"""Exercise manifest failure modes without invoking make or target executables."""
import contextlib
import io
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import build


class ManifestTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.out = self.root / 'artifacts'
        self.out.mkdir()
        self.patches = [patch.object(build, 'ROOT', self.root), patch.object(build, 'OUT', self.out),
                        patch.object(build, 'source_records', return_value=[])]
        for p in self.patches:
            p.start()
        self.records = {}
        for key, name in build.CORE_ARTIFACTS.items():
            path = self.out / name
            path.write_text('saved build artifact ' + key)
            self.records[key] = build.file_record(path, self.out)
        self.manifest = {'schema_version': 1, 'status': 'PASS', 'build_complete': True,
                         'build_exit_code': 0, 'build_id': 'fixture-build',
                         'sources': [], 'artifacts': self.records}
        self.save()

    def tearDown(self):
        for p in reversed(self.patches):
            p.stop()
        self.temp.cleanup()

    def save(self):
        build.write_json(self.out / build.MANIFEST, self.manifest)

    def check(self, expected, validator_called):
        with patch.object(build, 'validate_artifacts', return_value={'fixture': True}) as validator:
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(build.check_existing(), expected)
            self.assertEqual(validator.called, validator_called)

    def test_matching_success_manifest_rechecks(self):
        self.check(0, True)

    def test_changed_payload_rejected_before_validators(self):
        (self.out / build.CORE_ARTIFACTS['kernel']).write_text('replaced kernel')
        self.check(1, False)

    def test_nonzero_build_cannot_be_promoted_to_pass(self):
        self.manifest['build_exit_code'] = 2
        self.save()
        self.check(1, False)

    def test_in_progress_build_cannot_reuse_previous_artifacts(self):
        self.manifest['status'] = 'IN_PROGRESS'
        self.save()
        self.check(1, False)

    def test_missing_manifest_is_not_an_unproven_success(self):
        (self.out / build.MANIFEST).unlink()
        self.check(1, False)

    def test_current_config_does_not_replace_saved_config(self):
        (self.root / '.config').write_text('different current configuration')
        previous = (self.out / 'kernel.config').read_bytes()
        self.check(0, True)
        self.assertEqual((self.out / 'kernel.config').read_bytes(), previous)

    def test_changed_source_rejected(self):
        source = self.root / 'source.c'
        source.write_text('previous source')
        self.manifest['sources'] = [build.file_record(source, self.root)]
        self.save()
        source.write_text('changed source')
        self.check(1, False)

    def test_configure_failure_invalidates_old_success(self):
        with patch.object(build, 'configure', return_value=1), patch.object(build, 'run') as runner:
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(build.build(1), 1)
            runner.assert_not_called()
        saved = json.loads((self.out / build.MANIFEST).read_text())
        self.assertEqual(saved['status'], 'FAIL')
        self.assertFalse(saved['build_complete'])

    def test_failed_validator_prevents_recheck_pass(self):
        with patch.object(build, 'validate_artifacts', return_value={'rootfs': False}):
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(build.check_existing(), 1)

    def test_staging_comparison_rejects_old_compiler_inputs(self):
        kernel = self.root / 'build_dir/target-fixture/linux-realtek-luna_taroko/linux-6.18.31'
        relative = 'drivers/net/ethernet/realtek/luna_gpon.c'
        pairs = [(self.root / 'target/linux/realtek-luna/files-6.18' / relative, kernel / relative)]
        abi_relative = 'drivers/net/gpon/gpon_omci_mib_abi.h'
        abi = self.root / 'target/linux/gpon-common/files-6.18' / abi_relative
        pairs.extend([(abi, kernel / abi_relative),
                      (abi, self.root / 'build_dir/target-fixture/omci-mib-1' / abi.name)])
        for name, marker, category in [('gpon-provision', 'rtk_factory.c', 'utils'),
                                       ('omci-mib', 'omci-mib.c', 'utils'),
                                       ('ont-mongoose', 'mongoose.c', 'network/services')]:
            pairs.append((self.root / 'package' / category / name / 'src' / marker,
                          self.root / 'build_dir/target-fixture' / (name + '-1') / marker))
        for source, staged in pairs:
            for path in (source, staged):
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text('current source')
        self.assertTrue(build.staged_sources()['pass'])
        pairs[-1][1].write_text('old source in build directory')
        report = build.staged_sources()
        self.assertFalse(report['pass'])
        self.assertEqual(report['checked_files'], len(pairs))
        self.assertEqual(report['mismatched_or_missing'], [pairs[-1][0].relative_to(self.root).as_posix()])


if __name__ == '__main__':
    unittest.main()
