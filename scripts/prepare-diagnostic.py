#!/usr/bin/env python3
"""Export isolated diag1178 sources from an assembled, uncompiled tree."""
import argparse
import hashlib
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

BOARD = Path(__file__).resolve().parents[1]
PATCHES = BOARD / 'patches/diag1178'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--tree', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    tree = args.tree.resolve(strict=True)
    output = args.output.absolute()
    if output.exists() or output.is_symlink() or output.resolve().is_relative_to(tree):
        parser.error('choose a new directory outside the assembled tree')
    if (tree / 'kits/tb365fc').resolve() != BOARD / 'package':
        parser.error('the tree does not refer to this board checkout')
    cmdline = PATCHES / 'kernel-args.txt'
    raw = cmdline.read_bytes()
    if hashlib.sha256(raw).hexdigest() != 'eb06f9e628d239a0c85c696a288e4623cbd08309f8b8eda40b353e8fd8268a5d':
        parser.error('unexpected diagnostic boot arguments')
    arguments = raw.decode('ascii').splitlines()
    if not {'touch=4', 'auto-mode=3', 'auto-bcb-delay=600'}.issubset(arguments):
        parser.error('reset arguments missing')
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        stage = Path(tmp) / 'tree'
        for part in ('drivers/ArmCpu', 'drivers/GopFramebuffer', 'kits/tb365fc', 'scripts'):
            shutil.copytree(tree / part, stage / part, ignore=shutil.ignore_patterns('.git', '__pycache__'))
        subprocess.run([sys.executable, '-I', PATCHES / 'cpu.py', '--tree', stage], check=True)
        shutil.copyfile(cmdline, stage / 'kernel-args.txt')
        stage.rename(output)


if __name__ == '__main__':
    main()
