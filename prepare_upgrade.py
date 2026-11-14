#!/usr/bin/env python3
"""Prepare an isolated upstream update candidate without changing the active pin.

This checks source integration only. A clean merge is not a successful build or
hardware qualification. Existing destinations and upstream worktrees are never
modified, and no commit, tag, package or device update is created.
"""
import argparse
import datetime
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess

from prepare import relative, verify

ROOT = Path(__file__).resolve().parent


def git(directory, *args, check=True):
    result = subprocess.run(
        ['git', '-C', str(directory), *args], stdout=subprocess.PIPE,
        stderr=subprocess.PIPE, text=True, timeout=300)
    if check and result.returncode:
        raise RuntimeError(result.stderr.strip() or result.stdout.strip())
    return result


def within(root, name):
    path = root / relative(name)
    if '.git' in path.relative_to(root).parts:
        raise ValueError('source path enters Git metadata: ' + name)
    if root not in path.resolve().parents:
        raise ValueError('source path leaves its tree: ' + name)
    return path


def validate_inputs(port):
    lock = json.loads((port / 'upstream.lock.json').read_text())
    manifest = json.loads((port / 'source-manifest.json').read_text())
    if manifest.get('schema') != 2 or manifest['upstream_commit'] != lock['commit']:
        raise ValueError('source manifest and upstream lock disagree')
    if not re.fullmatch(r'[0-9a-f]{40}', lock['commit']):
        raise ValueError('baseline must be a complete commit ID')
    for patch in manifest['patches']:
        verify(within(port, patch['path']), patch)
        for name in patch['targets']:
            within(port, name)
    for entry in manifest['files']:
        within(port, entry['path'])
        if entry['mode'] not in (0o644, 0o755):
            raise ValueError('invalid source mode')
        if 'source' in entry:
            verify(within(port, entry['source']), entry)
    for name in manifest['removed']:
        within(port, name)
    return lock, manifest


def integrate_file(tree, patch_path, name):
    # Git treats --include as a wildmatch pattern, not as a literal filename.
    pattern = ''.join('\\' + char if char in '\\[]?*' else char for char in name)
    command = ['apply', '--whitespace=nowarn', '--include=' + pattern]
    if not git(tree, *command, '--numstat', patch_path).stdout.strip():
        raise ValueError('manifest target absent from patch: ' + name)
    row = {'path': name}
    if git(tree, *command, '--check', patch_path, check=False).returncode == 0:
        git(tree, *command, '--index', patch_path)
        row['method'] = 'direct'
    elif git(tree, *command, '--reverse', '--check', patch_path,
             check=False).returncode == 0:
        row['method'] = 'already_present'
    else:
        merged = git(tree, *command, '--3way', '--index', patch_path, check=False)
        row['method'] = 'three_way' if merged.returncode == 0 else 'conflict'
        row['detail'] = merged.stderr.strip()
    return row


def prepare_candidate(port, destination, revision, repository=None):
    port, destination = port.resolve(), destination.absolute()
    if destination.exists() or destination.is_symlink():
        raise ValueError('destination must not exist')
    if not revision or revision.startswith('-') or any(c.isspace() for c in revision):
        raise ValueError('revision must be a Git ref or commit, not an option')
    lock, manifest = validate_inputs(port)
    repository = repository or lock['repository']
    report = {
        'schema': 1, 'status': 'incomplete', 'baseline': lock['commit'],
        'requested_revision': revision, 'repository': repository,
        'recorded_at': datetime.datetime.now(datetime.timezone.utc).isoformat(),
        'patches': [], 'additive_files': [], 'conflicts': [],
        'active_pin_changed': False, 'build_tested': False,
        'hardware_tested': False,
        'input_sha256': {
            name: hashlib.sha256(path.read_bytes()).hexdigest()
            for name, path in (
                ('tool', Path(__file__)),
                ('upstream_lock', port / 'upstream.lock.json'),
                ('source_manifest', port / 'source-manifest.json'),
            )
        },
        'scope': 'Source integration candidate. Build, package ABI, storage '
                 'geometry and runtime behavior require separate validation.',
    }
    destination.mkdir(parents=True)
    destination = destination.resolve()
    # Keep the report outside the checkout so it cannot enter a source export.
    tree = destination / 'source'
    tree.mkdir()
    try:
        git(tree, 'init', '-q')
        git(tree, 'remote', 'add', 'origin', repository)
        # Full-index patches need the old blobs for three-way integration.
        git(tree, 'fetch', '--no-tags', '--depth=1', 'origin', lock['commit'])
        git(tree, 'fetch', '--no-tags', '--depth=1', 'origin', revision)
        target = git(tree, 'rev-parse', 'FETCH_HEAD^{commit}').stdout.strip()
        report['candidate_commit'] = target
        git(tree, 'checkout', '-q', '--detach', target)

        # An additive file may have appeared upstream since the original pin.
        # Reuse identical content, but never overwrite a different new file.
        # A regular file's executable bit can be normalized to the declared
        # port mode later; this is recorded separately from content conflicts.
        additive = [e for e in manifest['files'] if 'source' in e]
        for entry in additive:
            path = within(tree, entry['path'])
            if path.exists() or path.is_symlink():
                try:
                    verify(path, entry)
                except (OSError, ValueError):
                    report['conflicts'].append({
                        'path': entry['path'], 'kind': 'additive_file_collision'})
        if report['conflicts']:
            report['status'] = 'review_required'
            return report

        for patch in manifest['patches']:
            patch_path = str(within(port, patch['path']))
            row = {'path': patch['path'], 'sha256': patch['sha256'], 'files': []}
            # An upstream revision may contain only part of a patch group.
            # Integrating by file also preserves actual conflicted index stages
            # when another file in the group has already been removed upstream.
            for name in patch['targets']:
                change = integrate_file(tree, patch_path, name)
                row['files'].append(change)
                if change['method'] == 'conflict':
                    report['conflicts'].append({
                        'patch': patch['path'], 'kind': 'patch_integration',
                        'path': name, 'detail': change['detail'],
                    })
            methods = {entry['method'] for entry in row['files']}
            row['method'] = ('conflict' if 'conflict' in methods else
                             'three_way' if 'three_way' in methods else
                             next(iter(methods)) if len(methods) == 1 else 'mixed')
            report['patches'].append(row)
            if report['conflicts']:
                report['status'] = 'review_required'
                report['unmerged_files'] = git(tree, 'diff', '--name-only',
                                               '--diff-filter=U').stdout.splitlines()
                return report

        for entry in additive:
            path = within(tree, entry['path'])
            reused = path.exists()
            previous_mode = path.stat().st_mode & 0o777 if reused else None
            if not reused:
                path.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(within(port, entry['source']), path)
            verify(path, entry)
            path.chmod(entry['mode'])
            if path.stat().st_mode & 0o777 != entry['mode']:
                raise ValueError('prepared source mode differs: ' + entry['path'])
            git(tree, 'add', '--', entry['path'])
            row = {'path': entry['path'], 'method': 'already_present' if reused else 'added'}
            if reused and previous_mode != entry['mode']:
                row.update(method='mode_adjusted', previous_mode=previous_mode,
                           required_mode=entry['mode'])
            report['additive_files'].append(row)
        for name in manifest['removed']:
            path = within(tree, name)
            if path.exists() or path.is_symlink():
                raise ValueError('expected removal remains: ' + name)
        if git(tree, 'ls-files', '-u').stdout:
            raise ValueError('unresolved index entries remain')
        if target == lock['commit']:
            # On the unchanged baseline, require the same output as prepare.py.
            # Newer upstream files intentionally retain their merged contents.
            for entry in manifest['files']:
                path = within(tree, entry['path'])
                verify(path, entry)
                path.chmod(entry['mode'])
                if path.stat().st_mode & 0o777 != entry['mode']:
                    raise ValueError('prepared source mode differs: ' + entry['path'])
            report['baseline_manifest_verified'] = True
        report['changed_files'] = git(tree, 'diff', '--name-only', target).stdout.splitlines()
        # Leave a successful, newly created candidate in the same unstaged form
        # as prepare.py. This preserves the exporter's distinction between
        # modified upstream files and additive package/overlay sources. Never
        # reset a conflicted index: it is needed for the developer's review.
        git(tree, 'reset', '--mixed', '--quiet', target)
        report['status'] = 'source_ready'
        return report
    except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired) as error:
        report['status'] = 'integration_error'
        report['error'] = str(error)
        raise
    finally:
        (destination / 'upgrade-report.json').write_text(
            json.dumps(report, indent=2, sort_keys=True) + '\n')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('destination', type=Path)
    parser.add_argument('--ref', required=True, help='upstream branch, tag or commit to evaluate')
    args = parser.parse_args()
    report = prepare_candidate(ROOT, args.destination, args.ref)
    print(json.dumps({
        'status': report['status'], 'candidate_commit': report.get('candidate_commit'),
        'report': str(args.destination.absolute() / 'upgrade-report.json'),
        'source': str(args.destination.absolute() / 'source'),
        'conflicts': len(report['conflicts']),
    }, indent=2))
    return 0 if report['status'] == 'source_ready' else 2


if __name__ == '__main__':
    raise SystemExit(main())
