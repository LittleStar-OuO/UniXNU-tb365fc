#!/usr/bin/env python3
"""Offline source check. ROOT contains MaliMetal, mesa-git, metal2vulkan-ref,
Mali, dual_sys and the standalone build scripts. No scripts in ROOT are run.
--prepare NEW writes a sparse overlay, not a build tree: apply m2v/ over
metal2vulkan-ref at the pinned HEAD (not over another patched checkout),
MaliMetal/ over its HEAD, and keep bridge/ beside m2v/. No symlinks needed.
--plugin NEW only needs ROOT/MaliMetal; reconstructs the two .mm sources.
Hashes are SHA-256 of LF-normalized bytes. Git checks tracked changes against
HEAD plus nonignored additions; modes, generated SPV, local notes and Mesa's
CI documentation link are outside scope. Review changes before updating locks.

Build gaps (not verified by this check): diag896/rust.sh needs Rust >=1.98,
aarch64-apple-ios, locked offline Cargo cache, LLVM 19 and three assembled AIR
inputs (NMB_FIXTURE_AIR, NMB_FC_AIR, NMB_SCANOUT_AIR), NMB_RUNTIME_ID=mali-jm-test.
build-bridge-mali.sh alone uses different paths and no lock. Plugin: iOS 17.5
SDK, deployment 17.0, clang++/lld 19, Mali UAPI, Mesa headers, static bridge.
Mesa patches alone do not reproduce the ICD: diag917/compile.py reuses Ninja
commands, generated files and diag870/v9.a; build-shim.sh uses clang 24 and
an ICD hash suffix. diag986/plugin.sh checks 54a90cf2, diag1168 carries
9f262eb1; diag1168/build.sh references diag1147 trust, not a plugin rebuild.
No proven link between this source selection and shipped binaries.
Board packers require gpu/out/{mali-vk-probe,libvulkan_panfrost.dylib,ngpu-init};
include NativeMaliMetal.bundle explicitly for Metal. Trust needs original v2
bundle + signed trio + plugin executable and ALL bundle dylibs separately.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path, PureWindowsPath
import subprocess
import sys

HERE = Path(__file__).resolve().parent
M2V = 'metal2vulkan-ref'
MM = 'MaliMetal'
RUNTIME = 'crates/metal2vulkan-runtime'
DIAG = 'dual_sys/diag896/'
PLUGIN = ('metal-plugin/frontend/NativeBridgeMetalFrontend.mm',
          'metal-plugin/NativeMaliMetalPlugin.mm')
BRIDGE = ('NativeMetalBridge.rs', 'NativeMetalObjects.rs', 'scanout_convert.ll')
SOURCES = ('Mali/mali_uapi.h', 'mali-icd-shim.c', 'build-shim.sh',
           'build-plugin19b.sh', 'build-bridge-mali.sh', DIAG + 'rust.sh',
           DIAG + 'build.sh', DIAG + 'bridge/Cargo.toml', DIAG + 'bridge/Cargo.lock',
           DIAG + 'm2v/Cargo.toml', 'dual_sys/diag917/compile.py',
           'dual_sys/diag986/plugin.sh', 'dual_sys/diag1168/build.sh')


def local(root, name):
    if (PureWindowsPath(name).drive or '\\' in name or ':' in name or
            any(part in ('', '.', '..') for part in name.split('/'))):
        raise ValueError(f'unsafe relative path: {name}')
    path = root / name
    if path.resolve() != path or not path.is_relative_to(root):
        raise ValueError(f'indirect path: {name}')
    return path


def read(root, name):
    return local(root, name).read_bytes().replace(b'\r\n', b'\n')


def digest(data):
    return hashlib.sha256(data).hexdigest()


def git(repo, *args, data=None):
    env = dict(os.environ, GIT_OPTIONAL_LOCKS='0', GIT_NO_LAZY_FETCH='1',
               GIT_ALLOW_PROTOCOL='', GIT_CEILING_DIRECTORIES=str(repo.parent))
    return subprocess.check_output(['git', '-c', 'core.safecrlf=false',
                                    '-c', 'core.autocrlf=true', '-c', 'core.filemode=false',
                                    '-c', 'core.fsmonitor=false', *args],
                                   cwd=repo, env=env, input=data)


def changes(repo):
    scope = ['--', '.']
    if repo.name == 'mesa-git':
        scope.append(':(exclude).gitlab-ci/docs')
    tracked = git(repo, 'diff', '--no-ext-diff', '--no-textconv', '--name-only',
                  '-z', 'HEAD', *scope)
    extra = git(repo, 'ls-files', '-z', '--others', '--exclude-standard', *scope)
    ignored = {MM: {'metal-plugin/comp.spv', 'metal-plugin/comp2.spv'},
               M2V: {'diag752-ssbo-plan.md'}}
    paths = set((tracked + extra).decode().split('\0')) - {''} - ignored.get(repo.name, set())
    return {key: digest(read(repo, key)) for key in sorted(paths)}


def snapshot(root):
    repos = {name: local(root, name) for name in (MM, 'mesa-git', M2V)}
    heads = {}
    for name, repo in repos.items():
        if git(repo, 'rev-parse', '--show-prefix').strip():
            raise ValueError(f'not a checkout root: {name}')
        heads[name] = git(repo, 'rev-parse', 'HEAD').decode().strip()
    dirty = {name: changes(repo) for name, repo in repos.items()}
    # diag896 uses a separate runtime; never follow its sibling crate links.
    runtime = local(root, DIAG + 'm2v/' + RUNTIME)
    base = local(repos[M2V], RUNTIME)
    files = lambda p: {f.relative_to(p).as_posix() for f in p.rglob('*') if f.is_file()}
    if files(runtime) != files(base):
        raise ValueError('runtime file sets differ')
    overrides = {}
    for key in sorted(files(runtime)):
        data = read(runtime, key)
        if data != read(base, key):
            overrides[RUNTIME + '/' + key] = digest(data)
    for name in BRIDGE:
        if read(root, DIAG + 'bridge/src/' + name) != read(repos[MM], 'metal-plugin/bridge/' + name):
            raise ValueError(f'bridge diverged: {name}')
    return {'heads': heads, 'changes': dirty, 'runtimeOverrides': overrides,
            'external': {key: digest(read(root, key)) for key in SOURCES},
            'plugin': {key: digest(read(root, 'dual_sys/diag1168/' + Path(key).name)) for key in PLUGIN},
            'patch': digest(read(HERE, 'diag1168.patch'))}


def compare(expected, actual, key='inputs'):
    if isinstance(expected, dict):
        for name in sorted(expected.keys() | actual.keys()):
            if name not in expected or name not in actual:
                raise ValueError(f'{key}/{name}: unexpected or missing')
            compare(expected[name], actual[name], key + '/' + name)
    elif expected != actual:
        raise ValueError(f'{key}: mismatch ({actual})')


def write(out, name, data):
    target = local(out, name)
    target.parent.mkdir(parents=True, exist_ok=True)
    with target.open('xb') as stream:
        stream.write(data)


def prepare(root, out, lock, plugin_only):
    repo = local(root, MM)
    compare(lock['heads'][MM], git(repo, 'rev-parse', 'HEAD').decode().strip(), MM)
    patch = read(HERE, 'diag1168.patch')
    compare(lock['patch'], digest(patch), 'patch')
    if out.is_relative_to(root):
        raise ValueError('choose a new directory outside ROOT')
    out.mkdir()
    stage = out / MM
    for key in PLUGIN:
        write(stage, key, git(repo, 'show', 'HEAD:' + key))
    git(stage, '-c', 'core.autocrlf=false', 'apply', '--no-index', '--whitespace=nowarn', '-', data=patch)
    for key in PLUGIN:
        compare(lock['plugin'][key], digest(local(stage, key).read_bytes()), key)
    if plugin_only:
        return
    for key in BRIDGE:
        write(out, 'bridge/src/' + key, read(root, DIAG + 'bridge/src/' + key))
    for key in ('bridge/Cargo.toml', 'bridge/Cargo.lock'):
        write(out, key, read(root, DIAG + key))
    for key in sorted(lock['changes'][M2V].keys() | lock['runtimeOverrides'].keys()):
        prefix = DIAG + 'm2v/' if key in lock['runtimeOverrides'] else M2V + '/'
        write(out, 'm2v/' + key, read(root, prefix + key))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('root', type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--prepare', type=Path, metavar='NEW')
    mode.add_argument('--plugin', type=Path, metavar='NEW')
    args = parser.parse_args()
    root = args.root.resolve(strict=True)
    lock = json.loads(read(HERE, 'inputs.json'))
    if not args.plugin:
        compare(lock, snapshot(root))
        print('Pinned sources match (including runtime overrides).')
    dest = args.prepare or args.plugin
    if dest:
        prepare(root, dest.resolve(), lock, bool(args.plugin))
        print('Prepared sparse sources:', dest)
    print('Not a clean rebuild. See --help for toolchain, ICD and packaging gaps.')


if __name__ == '__main__':
    try:
        main()
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        sys.exit(str(error))
