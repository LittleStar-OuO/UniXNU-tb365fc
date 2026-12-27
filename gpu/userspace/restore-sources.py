#!/usr/bin/env python3
"""Replay the three pinned GPU histories in new, isolated Git repositories."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess

HERE = Path(__file__).resolve().parent
DATA = HERE / 'recovery'


def git(repo, *args, data=None):
    return subprocess.check_output(['git', '-C', repo, *args], input=data).decode().strip()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('sources', type=Path, help='parent of the three upstream Git repositories')
    parser.add_argument('output', type=Path, help='new directory for restored repositories')
    args = parser.parse_args()
    lock = json.loads((HERE / 'inputs.json').read_text())['heads']
    history = json.loads((DATA / 'history.json').read_text())
    if lock.keys() != history.keys():
        parser.error('inconsistent source list')
    args.output.mkdir()
    for name, target in lock.items():
        entry = history[name]
        src = (args.sources / name).resolve(strict=True)
        repo = args.output / name
        base = entry['base']
        patch = (DATA / (name + '.patch')).read_bytes()
        if hashlib.sha256(patch).hexdigest() != entry['sha256']:
            parser.error(f'corrupt patch for {name}')
        git(src, 'cat-file', '-e', base + '^{commit}')
        repo.mkdir()
        git(repo, 'init', '-q', '-b', 'restored')
        git(repo, 'fetch', '-q', '--no-tags', '--depth=1', src.as_uri(), base)
        git(repo, 'read-tree', base)
        pos = 0
        previous = base
        for step in entry['steps']:
            end = pos + step['length']
            raw = step['commit'].encode()
            if end > pos:
                git(repo, 'apply', '--cached', '--whitespace=nowarn', '-', data=patch[pos:end])
            tree = git(repo, 'write-tree')
            if not raw.startswith(f'tree {tree}\nparent {previous}\n'.encode()):
                parser.error(f'tree or parent mismatch at {step["oid"]}')
            previous = git(repo, 'hash-object', '-t', 'commit', '-w', '--stdin', data=raw)
            if previous != step['oid']:
                parser.error(f'commit mismatch at {step["oid"]}')
            pos = end
        if previous != target or pos != len(patch):
            parser.error(f'wrong final revision for {name}')
        git(repo, 'update-ref', 'refs/heads/restored', target)
        git(repo, 'checkout-index', '-a')
        git(repo, 'fsck', '--connectivity-only')
        print(name, target)


if __name__ == '__main__':
    main()
