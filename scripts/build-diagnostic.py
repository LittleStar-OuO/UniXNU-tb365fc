#!/usr/bin/env python3
"""Build an isolated diagnostic kernel with the Darwin counter fix."""
import argparse
import hashlib
from pathlib import Path
import subprocess
import sys

BOARD = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('framework', 'out', 'kernelcache', 'abi'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('-j', type=int, required=True)
    parser.add_argument('--process-life', action='store_true', help='Retain bounded exec and exit records for six UI service groups')
    args = parser.parse_args()
    framework = args.framework.resolve(strict=True)
    out = args.out.resolve(strict=True)
    if out == (framework / 'out').resolve() or args.j < 1:
        parser.error('use a dedicated diagnostic output and positive job count')
    sys.path.insert(0, str(framework / 'scripts'))
    from unixnu import cli, kernel
    options = cli.parser().parse_args(['build', 'kernel', '-D', str(BOARD), '--out', str(out),
                                       '--kernelcache', str(args.kernelcache.resolve(strict=True)), '-j', str(args.j)])
    ctx = cli.Context(options)
    ctx.refuse_example()
    ctx.need_config()
    tree = ctx.tree
    if tree.resolve() != tree or not tree.is_relative_to(out) or (ctx.work / 'kernel').exists():
        parser.error('expected a fresh isolated output tree')
    if tree.exists() and any(p.name != '.cache' for p in tree.iterdir()):
        parser.error('only source caches may be staged before the diagnostic build')
    modules = cli.prepare(ctx, ['kernel'])
    overlay = ctx.work / 'diag1178'
    subprocess.run([sys.executable, '-I', BOARD / 'scripts/prepare-diagnostic.py',
                    '--tree', tree, '--output', overlay], check=True)
    cpu = overlay / 'drivers/ArmCpu/ArmCpu.cpp'
    subprocess.run(['patch', '--batch', '--forward', '--fuzz=0', cpu, '-i',
                    BOARD / 'patches/diag1178/counter-darwin.patch'], cwd=overlay, check=True)
    if hashlib.sha256(cpu.read_bytes()).hexdigest() != '367bdef0ea92875df214af91a467e90265fd96c23e559f78b6e1f31efcf634fd':
        parser.error('unexpected ArmCpu counter source')
    subprocess.run([sys.executable, '-I', BOARD / 'scripts/stage-abi-reference.py',
                    '--tree', tree, '--input', args.abi], check=True)
    for name in ('drivers/ArmCpu', 'drivers/GopFramebuffer', 'kits/tb365fc'):
        link = tree / name
        if not link.is_symlink():
            parser.error(f'expected a module link: {link}')
        link.unlink()
        (overlay / name).rename(link)
    (overlay / 'scripts/build-arm-driver.py').replace(tree / 'scripts/build-arm-driver.py')
    if args.process_life:
        diagnostics = BOARD / 'patches/diag1178'
        mali = tree / 'kits/tb365fc/NativeMali.cpp'
        subprocess.run(['patch', '--batch', '--forward', '--fuzz=0', mali, '-i',
                        diagnostics / 'life-mali.patch'], check=True)
        if hashlib.sha256(mali.read_bytes()).hexdigest() != 'b4c353ab4f3b428bd3eb88c04ad841087b5563441fe8ad8a66559a5cdf7a91d1':
            parser.error('unexpected lifecycle probe source')
        ctx.board['kernel']['patch_series'].append(str(diagnostics / 'life.series'))
    kernel.build(ctx, modules)
    kernel.prelink(ctx)
    subprocess.run([sys.executable, '-I', BOARD / 'scripts/audit-diagnostic-kernel.py', '--tree', tree], check=True)


if __name__ == '__main__':
    main()
