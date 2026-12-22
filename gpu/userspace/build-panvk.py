#!/usr/bin/env python3
"""Build the JM ICD in a fresh directory with Mesa's host tools on PATH."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tarfile

HERE = Path(__file__).resolve().parent


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('mesa', 'sdk', 'drm-include', 'out'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--queue-error', action='store_true', help='Trace JM and runtime VK_ERROR_UNKNOWN sites')
    parser.add_argument('--icd-sync', action='store_true', help='Keep Vulkan and JM sync objects in the same ICD')
    parser.add_argument('--diag868-color', action='store_true', help='Replay the experimental v9 color-only access declaration')
    args = parser.parse_args()
    out = args.out.resolve()
    sdk = args.sdk.resolve(strict=True)
    drm = args.drm_include.resolve(strict=True)
    if any(c in str(sdk) + str(drm) for c in "'\r\n"):
        parser.error('unsupported Meson path')
    for name, digest in json.loads((HERE / 'drm-headers.json').read_text()).items():
        if hashlib.sha256((drm / name).read_bytes()).hexdigest() != digest:
            parser.error(f'DRM header mismatch: {name}')
    out.mkdir()
    src, build = out / 'src', out / 'build'
    src.mkdir()
    rev = json.loads((HERE / 'inputs.json').read_text())['heads']['mesa-git']
    env = dict(os.environ, GIT_NO_LAZY_FETCH='1', GIT_ALLOW_PROTOCOL='')
    with subprocess.Popen(['git', '-C', args.mesa, 'archive', rev, '--', 'VERSION', 'bin', 'build-support',
                           'include', 'meson.build', 'meson.options', 'src', 'subprojects'],
                          env=env, stdout=subprocess.PIPE) as git:
        with tarfile.open(fileobj=git.stdout, mode='r|') as archive:
            archive.extractall(src, filter='data')
        if git.wait():
            raise SystemExit('Incomplete pinned Mesa checkout')
    subprocess.run(['git', 'apply', '--no-index', HERE / 'panvk.patch'], cwd=src, check=True)
    for path, digest in json.loads((HERE / 'panvk.json').read_text()).items():
        if hashlib.sha256((src / path).read_bytes()).hexdigest() != digest:
            raise SystemExit(f'Source mismatch: {path}')
    if (src / 'src/panfrost/vulkan/NativeMaliABI.h').read_bytes() != (HERE.parents[1] / 'package/NativeMaliABI.h').read_bytes():
        raise SystemExit('Driver ABI differs from Mesa')
    if args.queue_error:
        subprocess.run(['git', 'apply', '--no-index', HERE / 'queue-error.patch'], cwd=src, check=True)
        for path, digest in {
            'src/panfrost/vulkan/jm/panvk_vX_gpu_queue.c': 'b70832b399938c42e15fb227d6512449bbd42dac0f45fa3420c035ce8c0db74c',
            'src/vulkan/runtime/vk_log.c': 'f54c50293437b80645ba0a701bce913286db64609ccbb6de224e3443ebcea60a',
        }.items():
            if hashlib.sha256((src / path).read_bytes()).hexdigest() != digest:
                raise SystemExit(f'Diagnostic source mismatch: {path}')
    if args.icd_sync:
        subprocess.run(['git', 'apply', '--no-index', HERE / 'icd-sync.patch'], cwd=src, check=True)
        for path, digest in {
            'src/vulkan/runtime/meson.build': '31d06e41eb53451ff640b9e8bf04895e8fbdaa3dd3a2029f3f44cd84a61a33b9',
            'src/vulkan/runtime/vk_drm_syncobj.c': 'edcf0301e979096260d50d2d5234cd5274f62d9f1216cb623176d1cfc701249c',
        }.items():
            if hashlib.sha256((src / path).read_bytes()).hexdigest() != digest:
                raise SystemExit(f'Sync provider source mismatch: {path}')
    if args.diag868_color:
        subprocess.run(['git', 'apply', '--no-index', HERE / 'v9-color.patch'], cwd=src, check=True)
        physical = src / 'src/panfrost/vulkan/panvk_vX_physical_device.c'
        if hashlib.sha256(physical.read_bytes()).hexdigest() != '965ac2c6146fbe5bff7be19a44bfab3641521de68c564fcde0afe453f4867ae4':
            raise SystemExit('Unexpected v9 color access source')
    cross = out / 'ios.ini'
    cross.write_text(f"""[constants]
flags = ['--target=arm64-apple-ios17.0', '-fuse-ld=lld-19', '-isysroot', '{sdk}', '-Wl,-platform_version,ios,17.0,17.0']
defines = ['-DHAVE_STRUCT_TIMESPEC', '-UHAVE_DLADDR', '-UHAVE_LIBUNWIND', '-DHAVE_FUNC_ATTRIBUTE_PACKED', '-DHAVE_LIBDRM', '-I{drm}']
[binaries]
c = ['clang-19'] + flags
cpp = ['clang++-19'] + flags
objc = ['clang-19'] + flags
objcpp = ['clang++-19'] + flags
ar = 'llvm-ar-19'
strip = 'llvm-strip-19'
pkg-config = 'pkg-config'
[host_machine]
system = 'darwin'
cpu_family = 'aarch64'
cpu = 'arm64'
endian = 'little'
[properties]
needs_exe_wrapper = true
[built-in options]
c_args = defines
cpp_args = defines
""")
    opts = ['buildtype=release', 'vulkan-drivers=panfrost', 'mesa-clc=system', 'precomp-compiler=system',
            'opengl=false', 'build-tests=false', 'b_ndebug=true']
    opts.extend(x + '=' for x in ('gallium-drivers', 'platforms', 'tools', 'video-codecs', 'vulkan-layers'))
    opts.extend(x + '=disabled' for x in ('llvm', 'zstd', 'libunwind', 'spirv-tools', 'glx', 'egl', 'gbm',
                                          'gles1', 'gles2', 'shared-glapi', 'xmlconfig', 'shader-cache', 'zlib'))
    subprocess.run(['meson', 'setup', build, src, '--cross-file', cross, '--wrap-mode=nodownload',
                    *['-D' + opt for opt in opts]], check=True)
    subprocess.run(['ninja', '-C', build, '-j', '6', 'src/panfrost/vulkan/libvulkan_panfrost.dylib'], check=True)

    if args.icd_sync:
        library = build / 'src/panfrost/vulkan/libvulkan_panfrost.dylib'
        symbols = subprocess.check_output(['llvm-nm-19', library], text=True).splitlines()
        for name in ('vk_drm_syncobj_get_type', 'vk_drm_syncobj_finish', 'vk_drm_syncobj_copy_payloads',
                     'drmSyncobjCreate', 'drmSyncobjSignal', 'drmSyncobjWait', 'drmSyncobjDestroy'):
            if [line.split()[-2] for line in symbols if line.endswith(' _' + name)] != ['t']:
                raise SystemExit(f'Expected one local ICD definition: {name}')


if __name__ == '__main__':
    main()
