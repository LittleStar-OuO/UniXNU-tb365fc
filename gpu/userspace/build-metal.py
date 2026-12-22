#!/usr/bin/env python3
"""Cross-build the Metal plugin from pinned Git objects, without executing legacy diagnostic scripts."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys
import tarfile

HERE = Path(__file__).resolve().parent
LOCK = json.loads((HERE / 'inputs.json').read_text())


def verify(path, expected):
    if hashlib.sha256(path.read_bytes().replace(b'\r\n', b'\n')).hexdigest() != expected:
        sys.exit(f'Unqualified source: {path}')


def export(repo, name, dest, *paths):
    rev = LOCK['heads'][name]
    env = dict(os.environ, GIT_ALLOW_PROTOCOL='', GIT_NO_LAZY_FETCH='1')
    dest.mkdir()
    with subprocess.Popen(['git', '-C', repo, 'archive', rev, '--', *paths], stdout=subprocess.PIPE, env=env) as git:
        with tarfile.open(fileobj=git.stdout, mode='r|') as archive:
            archive.extractall(dest, filter='data')
        if git.wait():
            sys.exit(f'Cannot export {name} at {rev}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('metal', 'm2v', 'mesa', 'mali', 'sdk', 'out'):
        parser.add_argument('--' + name, type=Path, required=True)
    probe = parser.add_mutually_exclusive_group()
    probe.add_argument('--widget-handoff', action='store_true', help='Correlate widget writebacks and fragment texture bindings')
    probe.add_argument('--service-visibility', action='store_true', help='Sample service metadata after the UI sequence, retaining GOP errors')
    probe.add_argument('--fetch-error', action='store_true', help='Distinguish rejected framebuffer fetch inputs')
    probe.add_argument('--gop-error', action='store_true', help='Log Metal failure details for the first 32 failed scanout copies')
    probe.add_argument('--diag1179', action='store_true', help='Use the 1024-point delayed readback probe')
    args = parser.parse_args()
    sdk = args.sdk.resolve(strict=True)
    header = args.mali.resolve(strict=True) / 'mali_uapi.h'
    verify(header, LOCK['external']['Mali/mali_uapi.h'])
    out = args.out.resolve()
    out.mkdir()
    metal, mesa, bridge = (out / n for n in ('metal', 'mesa', 'bridge'))
    bridge.mkdir()
    m2v = bridge / 'm2v'
    export(args.m2v, 'metal2vulkan-ref', m2v, 'Cargo.toml', 'crates', 'LICENSE*', 'README.md')
    export(args.metal, 'MaliMetal', metal, 'metal-plugin')
    export(args.mesa, 'mesa-git', mesa, 'include')
    for directory, patch in [(m2v, 'runtime.patch'), (metal, 'diag1168.patch')]:
        subprocess.run(['git', 'apply', '--no-index', HERE / patch], cwd=directory, check=True)
    for name, digest in (LOCK['changes']['metal2vulkan-ref'] | LOCK['runtimeOverrides']).items():
        verify(m2v / name, digest)
    for name, digest in LOCK['plugin'].items():
        verify(metal / name, digest)
    src = metal / 'metal-plugin'
    if args.diag1179:
        patch = HERE.parents[1] / 'patches/diag1179/sampling.patch'
        subprocess.run(['git', 'apply', '--no-index', patch], cwd=src, check=True)
        verify(src / 'NativeMaliMetalPlugin.mm', '164b6a42a9c6d17da0ccdc2934d9db900bc1c3e6fb8caebfb2891aa6cb0c8e20')
    if args.fetch_error:
        subprocess.run(['git', 'apply', '--no-index', HERE / 'fetch-error.patch'], cwd=m2v, check=True)
        verify(m2v / 'crates/metal2vulkan-runtime/src/render.rs', '1eab632e98807479610b198eee657dfcd2b470a5339d9d6e636ed1dfb794bde3')
    if args.gop_error or args.service_visibility or args.widget_handoff:
        subprocess.run(['git', 'apply', '--no-index', HERE / 'gop-error.patch'], cwd=src, check=True)
        verify(src / 'NativeMaliMetalPlugin.mm', 'e484afb64dff52d46568e5b5e9d9a6bcf74242e56f54790392a009dc214f433b')
    if args.service_visibility:
        subprocess.run(['git', 'apply', '--no-index', HERE / 'service-visibility.patch'], cwd=src, check=True)
        verify(src / 'NativeMaliMetalPlugin.mm', '9da50c5ea1a5aa5f1fa9e4593b150dbbcfa14e2b3496f7c2ed2b318214411553')
    if args.widget_handoff:
        subprocess.run(['git', 'apply', '--no-index', HERE / 'widget-handoff.patch'], cwd=src / 'frontend', check=True)
        verify(src / 'frontend/NativeBridgeMetalFrontend.mm', 'c91d0ce1be6fc4bfffe91d78ab59bf0fd4c55b3548ea7ec0f25210908030c847')
    (bridge / 'src').mkdir(parents=True)
    for name in ('NativeMetalBridge.rs', 'NativeMetalObjects.rs', 'scanout_convert.ll'):
        shutil.copyfile(src / 'bridge' / name, bridge / 'src' / name)
    for name in ('Cargo.toml', 'Cargo.lock'):
        shutil.copyfile(HERE / ('bridge.' + name), bridge / name)
    fixtures = m2v / 'crates/metal2vulkan-validation/fixtures/public'
    env = dict(os.environ, SDKROOT=str(sdk), IPHONEOS_DEPLOYMENT_TARGET='17.0', NMB_RUNTIME_ID='mali-jm-test',
               CC_aarch64_apple_ios='clang-19', AR_aarch64_apple_ios='llvm-ar-19',
               CFLAGS_aarch64_apple_ios=f'-target arm64-apple-ios17.0 -isysroot "{sdk}"',
               CARGO_TARGET_AARCH64_APPLE_IOS_LINKER='clang-19', CARGO_TARGET_DIR=str(bridge / 'target'))
    # Cargo includes RUSTFLAGS in crate IDs, so expand the path only after Cargo invokes rustc.
    wrapper = out / 'rustc-remap'
    wrapper.write_text('#!/bin/sh\nexec "$@" "--remap-path-prefix=$TB365FC_BUILD_ROOT=/tb365fc"\n')
    wrapper.chmod(0o700)
    env.update(RUSTC_WRAPPER=str(wrapper), TB365FC_BUILD_ROOT=str(out))
    for key, source in [('NMB_FIXTURE_AIR', fixtures / 'examples/runtime_examples.ll'),
                        ('NMB_FC_AIR', fixtures / 'kernel_function_constant_gate_fold.ll'),
                        ('NMB_SCANOUT_AIR', bridge / 'src/scanout_convert.ll')]:
        target = bridge / (source.stem + '.air')
        subprocess.run(['llvm-as-19', source.relative_to(out), '-o', target], cwd=out, check=True)
        env[key] = str(target)
    subprocess.run(['cargo', 'build', '--locked', '--offline', '--release', '--target', 'aarch64-apple-ios'],
                   cwd=bridge, env=env, check=True)
    bundle = out / 'NativeMaliMetal.bundle'
    bundle.mkdir()
    lib = bridge / 'target/aarch64-apple-ios/release/libnative_metal_bridge.a'
    subprocess.run(['clang++-19', '-target', 'arm64-apple-ios17.0', '-isysroot', sdk, '-O2', '-g0', '-std=c++17',
                    '-fobjc-arc', f'-ffile-prefix-map={out}=/tb365fc', '-Wno-deprecated-declarations', '-I', src, '-I', src / 'frontend', '-I', header.parent,
                    '-I', mesa / 'include', '-I', mesa / 'include/drm-uapi', '-bundle', '-fuse-ld=lld',
                    '-B' + str(Path(shutil.which('ld64.lld-19')).resolve().parent), '-Wl,-adhoc_codesign', '-Wl,-dead_strip',
                    '-Wl,-U,_MGCopyAnswer', '-Wl,-U,_IOConnectCallMethod', '-Wl,-U,_IOConnectCallStructMethod',
                    '-x', 'objective-c++', src / 'NativeMaliMetalPlugin.mm', src / 'frontend/NativeBridgeMetalFrontend.mm',
                    '-x', 'none', lib.relative_to(out), '-Wl,-S', '-lobjc', '-lc++', '-framework', 'Foundation', '-framework', 'Metal',
                    '-framework', 'IOSurface', '-framework', 'ImageIO', '-framework', 'CoreGraphics',
                    '-o', bundle / 'NativeMaliMetal'], cwd=out, check=True)
    (bundle / 'Info.plist').write_bytes(plistlib.dumps(dict(CFBundleIdentifier='io.github.ken-u.NativeMaliMetal',
        CFBundleExecutable='NativeMaliMetal', CFBundlePackageType='BNDL', CFBundleVersion='1',
        CFBundleShortVersionString='1', NSPrincipalClass='NativeMaliMetalDevice', MinimumOSVersion='17.0')))
    print('Metal executable built; Vulkan ICD, shim and probes must be staged separately.')


if __name__ == '__main__':
    main()
