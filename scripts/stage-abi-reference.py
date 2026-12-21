#!/usr/bin/env python3
"""Install the measured 21H461 ABI references as audit data, never as link inputs."""
import argparse
from hashlib import sha256
from pathlib import Path
import subprocess
import sys

DISPLAY = 'native-owner-mobile-graphics-candidate'
HID = 'native-owner-ufs-cpu-desktop-v9-hid-init-candidate'
CHECKPOINT = 'darwinboot-owner-hvf-mobile-graphics-legacy-class/gdb-stop.json'
IMAGE_HASH = 'dc24dab776bd8e7d038c0d00ac6a4584a0ab4c8a8d709c326c01918b09b222eb'
FILES = {
    f'xnu-prelink/{DISPLAY}.macho': IMAGE_HASH,
    f'xnu-prelink/{HID}.macho': IMAGE_HASH,
    f'xnu-prelink/{DISPLAY}.json': '2fc08c41d7df375c5681285b0554f82e0e032aab0aa9dcd25b7b922c923a6a58',
    f'xnu-prelink/{HID}.json': 'b5d345bdf76c7bfeeee62ba5b8a89a9b63b6de9ddbbfd3571730c21d0cee923f',
    CHECKPOINT: 'dbcbef69106b708c2847dd27ab22b9cec4b781cc7ddd42fae15abf003977467b',
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--tree', required=True, type=Path)
    parser.add_argument('--input', required=True, type=Path)
    args = parser.parse_args()
    source = args.input.resolve(strict=True)
    tree = args.tree.resolve(strict=True)
    build = (tree / 'build').resolve(strict=True)
    audit = tree / 'scripts/audit-mobile-graphics-legacy.py'
    if build == source or not audit.is_file() or not (tree / 'kits/tb365fc/NativeMali.cpp').is_file():
        parser.error('expected a separate, assembled TB365FC build tree')
    inputs = {}
    for name, digest in FILES.items():
        data = (source / name).read_bytes()
        if sha256(data).hexdigest() != digest:
            parser.error(f'ABI input mismatch: {name}')
        dest = build / name
        if dest.resolve() != dest or dest.is_symlink():
            parser.error(f'indirect ABI destination: {dest}')
        if dest.exists():
            if dest.read_bytes() != data:
                parser.error(f'refusing to replace different ABI data: {dest}')
        else:
            inputs[dest] = data
    report = build / 'display-analysis/mobile-graphics-legacy-abi.json'
    if report.resolve() != report or report.is_symlink():
        parser.error('indirect display report path')
    for dest, data in inputs.items():
        dest.parent.mkdir(parents=True, exist_ok=True)
        with dest.open('xb') as stream:
            stream.write(data)
    report.parent.mkdir(exist_ok=True)
    subprocess.run([sys.executable, '-I', audit], cwd=tree, check=True)


if __name__ == '__main__':
    main()
