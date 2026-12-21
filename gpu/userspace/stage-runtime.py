#!/usr/bin/env python3
"""Stage the freshly built plugin, loader, PanVK library and probes for build-gpu-runtime.py."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('metal', 'metal-out', 'panvk-out', 'sdk', 'mali', 'out'):
        parser.add_argument('--' + key, type=Path, required=True)
    args = parser.parse_args()
    out = args.out.absolute()
    if out.exists() or out.is_symlink():
        parser.error('output must be a new directory')
    lock = json.loads((HERE / 'inputs.json').read_text())
    rev = lock['heads']['MaliMetal']
    sdk = args.sdk.resolve(strict=True)
    mali = args.mali.resolve(strict=True)
    src = args.panvk_out.resolve(strict=True) / 'src'
    plugin = args.metal_out.resolve(strict=True) / 'NativeMaliMetal.bundle'
    for file in (mali / 'mali_uapi.h', HERE / 'mali-icd-shim.c'):
        key = 'Mali/mali_uapi.h' if file.name == 'mali_uapi.h' else file.name
        if hashlib.sha256(file.read_bytes().replace(b'\r\n', b'\n')).hexdigest() != lock['external'][key]:
            parser.error(f'unqualified source: {file}')
    with tempfile.TemporaryDirectory(dir=out.parent) as tmp:
        work = Path(tmp).resolve()
        stage = work / 'runtime'
        bundle = stage / plugin.name
        bundle.mkdir(parents=True)
        for name in ('Info.plist', 'NativeMaliMetal'):
            shutil.copyfile(plugin / name, bundle / name)
        for path in ('darwin-drm/drm_darwin.c', 'darwin-drm/include/xf86drm.h',
                     'darwin-drm/include/sys/sysinfo.h', 'darwin-drm/include/sys/sysmacros.h',
                     'mesa-build/fix-weak-imports.py'):
            target = work / path
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(subprocess.check_output(['git', '-C', args.metal, 'show', rev + ':' + path],
                               env=dict(os.environ, GIT_ALLOW_PROTOCOL='', GIT_NO_LAZY_FETCH='1')))
        fix = work / 'mesa-build/fix-weak-imports.py'
        if hashlib.sha256(fix.read_bytes()).hexdigest() != 'd5fccb68a8d0e174648ad4ec74b312f0194fb227e0c9f03167123a8a335bbc5d':
            parser.error('unexpected weak import tool')
        icd = bundle / 'libvulkan_panfrost_icd.dylib'
        shutil.copyfile(src.parent / 'build/src/panfrost/vulkan/libvulkan_panfrost.dylib', icd)
        subprocess.run([sys.executable, '-I', fix, icd], check=True)
        basename = icd.stem + '_' + hashlib.sha256(icd.read_bytes()).hexdigest()[:8] + icd.suffix
        shutil.copyfile(icd, bundle / basename)
        shutil.copyfile(icd, stage / 'libvulkan_panfrost.dylib')
        flags = ['-target', 'arm64-apple-ios17.0', '-isysroot', sdk, '-O2', '-I', src / 'include',
                 '--ld-path=' + shutil.which('ld64.lld-19'), '-Wl,-platform_version,ios,17.0,17.5', '-Wl,-adhoc_codesign', '-Wl,-dead_strip']
        for name in ('mali-vk-probe', 'ngpu-init'):
            subprocess.run(['clang-19', *flags, HERE.parent / 'probe' / (name.replace('-', '_') + '.c'),
                            '-o', stage / name], check=True)
        loader = bundle / 'libvulkan_panfrost.dylib'
        subprocess.run(['clang-24', *flags, '-std=c11', '-fPIC', '-DHAVE_STRUCT_TIMESPEC', '-DHAVE_CLOCK_GETTIME',
                        '-DHAVE_PTHREAD', '-I', src / 'include/drm-uapi', '-I', src / 'src', '-I', src / 'src/util',
                        '-I', src / 'src/vulkan/runtime', '-I', work / 'darwin-drm/include', '-I', mali,
                        f'-DICD_BASENAME="{basename}"', '-dynamiclib',
                        '-Wl,-install_name,@rpath/libvulkan_panfrost.dylib', HERE / 'mali-icd-shim.c',
                        work / 'darwin-drm/drm_darwin.c', '-framework', 'IOKit', '-framework', 'CoreFoundation',
                        '-lobjc', '-lc++', '-o', loader], check=True)
        if basename.encode() not in loader.read_bytes():
            parser.error('loader and ICD disagree')
        stage.rename(out)
        print('Staged', basename, 'in', out)


if __name__ == '__main__':
    main()
