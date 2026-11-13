"""Exercise candidate integration with actual, disposable Git repositories."""
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile
import unittest

from prepare_upgrade import prepare_candidate


class CandidateTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.upstream = self.root / 'upstream'
        self.port = self.root / 'port'
        self.destination = self.root / 'candidate'
        self.upstream.mkdir()
        self.port.mkdir()
        self.git('init', '-q')
        self.git('config', 'user.name', 'Integration fixture')
        self.git('config', 'user.email', 'fixture@example.invalid')
        self.original = ''.join('setting_%02d=original\n' % i for i in range(40))
        (self.upstream / 'settings.conf').write_text(self.original)
        (self.upstream / 'obsolete.conf').write_text('obsolete configuration\n')
        self.baseline = self.commit('Baseline fixture')
        # Local upload-pack may refuse old, unadvertised commits. Keep the
        # baseline advertised as a normal upstream release would be.
        self.git('branch', 'fixture-baseline', self.baseline)

        self.modified = self.original.replace('setting_20=original', 'setting_20=port')
        (self.upstream / 'settings.conf').write_text(self.modified)
        (self.upstream / 'obsolete.conf').unlink()
        patch = self.git('diff', '--full-index', self.baseline)
        (self.port / 'port.patch').write_text(patch)
        self.git('restore', '--', '.')
        (self.port / 'extra.sh').write_text('#!/bin/sh\nexit 0\n')

        self.manifest = {
            'schema': 2, 'upstream_commit': self.baseline,
            'files': [
                dict(self.record(self.modified.encode()), path='settings.conf',
                     mode=0o644, patch='port.patch'),
                dict(self.record((self.port / 'extra.sh').read_bytes()),
                     path='tools/extra.sh', source='extra.sh', mode=0o755),
            ],
            'patches': [dict(self.record(patch.encode()), path='port.patch',
                             targets=['settings.conf', 'obsolete.conf'])],
            'removed': ['obsolete.conf'],
        }
        self.lock = {'commit': self.baseline, 'repository': str(self.upstream)}
        (self.port / 'upstream.lock.json').write_text(json.dumps(self.lock))
        self.save_manifest()
        self.original_lock = (self.port / 'upstream.lock.json').read_bytes()

    def git(self, *args, directory=None):
        return subprocess.check_output(
            ['git', '-C', str(directory or self.upstream), *args],
            text=True, stderr=subprocess.PIPE)

    def commit(self, message):
        self.git('add', '-A')
        self.git('-c', 'commit.gpgsign=false', 'commit', '-qm', message)
        return self.git('rev-parse', 'HEAD').strip()

    @staticmethod
    def record(data):
        return {'bytes': len(data), 'sha256': hashlib.sha256(data).hexdigest()}

    def save_manifest(self):
        (self.port / 'source-manifest.json').write_text(json.dumps(self.manifest))

    def prepare(self, revision=None):
        report = prepare_candidate(self.port, self.destination, revision or self.baseline)
        self.assertEqual((self.port / 'upstream.lock.json').read_bytes(), self.original_lock)
        self.assertEqual(json.loads((self.destination / 'upgrade-report.json').read_text()), report)
        self.assertFalse(report['build_tested'])
        self.assertFalse(report['hardware_tested'])
        self.assertEqual(self.git('status', '--porcelain'), '')
        return report, self.destination / 'source'

    def test_baseline_is_exact_and_preserves_executable_mode(self):
        report, tree = self.prepare()
        self.assertEqual(report['status'], 'source_ready')
        self.assertTrue(report['baseline_manifest_verified'])
        self.assertEqual(report['patches'][0]['method'], 'direct')
        self.assertEqual((tree / 'settings.conf').read_text(), self.modified)
        self.assertFalse((tree / 'obsolete.conf').exists())
        self.assertEqual((tree / 'tools/extra.sh').stat().st_mode & 0o777, 0o755)
        self.assertEqual(self.git('rev-parse', 'HEAD', directory=tree).strip(), self.baseline)
        self.assertEqual(self.git('diff', '--cached', '--name-only', directory=tree), '')
        self.assertEqual(self.git('ls-files', '--others', '--exclude-standard', directory=tree),
                         'tools/extra.sh\n')

    def test_three_way_keeps_independent_upstream_edit(self):
        upstream_edit = self.original.replace('setting_18=original', 'setting_18=upstream')
        (self.upstream / 'settings.conf').write_text(upstream_edit)
        revision = self.commit('Independent upstream change near port change')
        report, tree = self.prepare(revision)
        self.assertEqual(report['status'], 'source_ready')
        self.assertEqual(report['patches'][0]['method'], 'three_way')
        self.assertEqual((tree / 'settings.conf').read_text(),
                         upstream_edit.replace('setting_20=original', 'setting_20=port'))

    def test_upstream_already_contains_patch_and_additive_file(self):
        (self.upstream / 'settings.conf').write_text(self.modified)
        (self.upstream / 'obsolete.conf').unlink()
        (self.upstream / 'tools').mkdir()
        extra = self.upstream / 'tools/extra.sh'
        extra.write_bytes((self.port / 'extra.sh').read_bytes())
        extra.chmod(0o755)
        report, _ = self.prepare(self.commit('Port changes accepted upstream'))
        self.assertEqual(report['status'], 'source_ready')
        self.assertEqual(report['patches'][0]['method'], 'already_present')
        self.assertEqual(report['additive_files'][0]['method'], 'already_present')
        self.assertEqual(report['changed_files'], [])

    def test_conflicting_edit_is_left_for_review(self):
        upstream_edit = self.original.replace('setting_20=original', 'setting_20=upstream')
        (self.upstream / 'settings.conf').write_text(upstream_edit)
        revision = self.commit('Conflicting upstream change')
        report, tree = self.prepare(revision)
        self.assertEqual(report['status'], 'review_required')
        self.assertIn('settings.conf', report['unmerged_files'])
        self.assertIn('<<<<<<<', (tree / 'settings.conf').read_text())
        self.assertEqual(len(self.git('ls-files', '-u', directory=tree).splitlines()), 3)
        self.assertFalse((tree / 'tools/extra.sh').exists())

    def test_upstream_already_removed_one_file_in_patch_group(self):
        (self.upstream / 'obsolete.conf').unlink()
        report, tree = self.prepare(self.commit('Upstream accepts just the removal'))
        self.assertEqual(report['status'], 'source_ready')
        self.assertEqual(report['patches'][0]['method'], 'mixed')
        methods = {e['path']: e['method'] for e in report['patches'][0]['files']}
        self.assertEqual(methods, {'settings.conf': 'direct', 'obsolete.conf': 'already_present'})
        self.assertEqual((tree / 'settings.conf').read_text(), self.modified)

    def test_already_removed_file_does_not_hide_another_files_conflict(self):
        (self.upstream / 'obsolete.conf').unlink()
        (self.upstream / 'settings.conf').write_text(
            self.original.replace('setting_20=original', 'setting_20=upstream'))
        report, tree = self.prepare(self.commit('Accepted removal and conflicting edit'))
        self.assertEqual(report['status'], 'review_required')
        self.assertEqual(report['unmerged_files'], ['settings.conf'])
        self.assertIn('<<<<<<<', (tree / 'settings.conf').read_text())
        self.assertEqual(len(self.git('ls-files', '-u', directory=tree).splitlines()), 3)

    def test_identical_additive_file_gets_declared_executable_bit(self):
        (self.upstream / 'tools').mkdir()
        extra = self.upstream / 'tools/extra.sh'
        extra.write_bytes((self.port / 'extra.sh').read_bytes())
        extra.chmod(0o644)
        report, tree = self.prepare(self.commit('Same source with different executable bit'))
        self.assertEqual(report['status'], 'source_ready')
        self.assertEqual(report['additive_files'], [{
            'path': 'tools/extra.sh', 'method': 'mode_adjusted',
            'previous_mode': 0o644, 'required_mode': 0o755}])
        self.assertEqual((tree / 'tools/extra.sh').read_bytes(), extra.read_bytes())
        self.assertEqual((tree / 'tools/extra.sh').stat().st_mode & 0o777, 0o755)

    def test_additive_collision_stops_before_applying_patch(self):
        (self.upstream / 'tools').mkdir()
        (self.upstream / 'tools/extra.sh').write_text('new upstream implementation\n')
        revision = self.commit('Upstream adds file at port path')
        report, tree = self.prepare(revision)
        self.assertEqual(report['status'], 'review_required')
        self.assertEqual(report['conflicts'], [
            {'path': 'tools/extra.sh', 'kind': 'additive_file_collision'}])
        self.assertEqual((tree / 'settings.conf').read_text(), self.original)
        self.assertEqual((tree / 'tools/extra.sh').read_text(), 'new upstream implementation\n')
        self.assertEqual(self.git('status', '--porcelain', directory=tree), '')

    def test_additive_symlink_cannot_overwrite_external_file(self):
        outside = self.root / 'outside'
        outside.write_text('keep this\n')
        (self.upstream / 'tools').symlink_to(self.root, target_is_directory=True)
        revision = self.commit('Upstream symlink in additive path')
        with self.assertRaisesRegex(ValueError, 'leaves its tree'):
            self.prepare(revision)
        self.assertEqual(outside.read_text(), 'keep this\n')
        report = json.loads((self.destination / 'upgrade-report.json').read_text())
        self.assertEqual(report['status'], 'integration_error')

    def test_existing_destination_is_untouched(self):
        self.destination.mkdir()
        (self.destination / 'saved').write_text('existing work\n')
        with self.assertRaisesRegex(ValueError, 'must not exist'):
            self.prepare()
        self.assertEqual(list(self.destination.iterdir()), [self.destination / 'saved'])
        self.assertEqual((self.destination / 'saved').read_text(), 'existing work\n')

    def test_bad_hash_rejected_before_creating_destination(self):
        (self.port / 'extra.sh').write_text('altered source\n')
        with self.assertRaisesRegex(ValueError, 'mismatch'):
            self.prepare()
        self.assertFalse(self.destination.exists())

    def test_git_metadata_path_rejected_before_preparation(self):
        self.manifest['files'][1]['path'] = '.git/hooks/post-checkout'
        self.save_manifest()
        with self.assertRaisesRegex(ValueError, 'Git metadata'):
            self.prepare()
        self.assertFalse(self.destination.exists())

    def test_baseline_must_match_final_manifest(self):
        self.manifest['files'][0]['sha256'] = '0' * 64
        self.save_manifest()
        with self.assertRaisesRegex(ValueError, 'hash mismatch'):
            self.prepare()
        report = json.loads((self.destination / 'upgrade-report.json').read_text())
        self.assertEqual(report['status'], 'integration_error')


if __name__ == '__main__':
    unittest.main()
