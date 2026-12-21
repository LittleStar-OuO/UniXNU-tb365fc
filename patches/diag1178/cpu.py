#!/usr/bin/env python3
"""Prepare diag1178 once in a disposable, materialized TB365FC tree.

Run after the last tree export, before kernel.build_archives. Do not reassemble
or reuse this tree for normal builds. Both archives use the normal board plan.
"""
import argparse
import hashlib
from pathlib import Path
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
KIT = Path('kits/tb365fc')
CPU = Path('drivers/ArmCpu')
# Final LF source fingerprints, not object hashes. The CPU delta starts at
# ArmCpu 9066b53b and includes the SPI-600 and self-IPI changes from 1168.
EXPECTED = {
    CPU / 'ArmCpu.cpp': '540a1fa171c90dbe2871bb9cd9c30b74aa6eafc7e87436a2ddb07f947a246241',
    CPU / 'ResetGuard.hpp': '5081197bd84c8308f49087a398aaaadc2b5dfbe40ba08a2b17af215e47313d8e',
    KIT / 'NativeMali.cpp': 'ed25a67b037988e220fa0656a99ea6da79a6e8ad99556a52cca8965b22208c15',
    KIT / 'LegacyDisplayProbe.cpp': '3ea892056db0dfe3bb02fd419f1ca65b38b9594c6d46cb3621a0266423352cdb',
    KIT / 'HidInputProbe.cpp': '2ce8de362091925edd3bf20994ed8b213af0cf049995f431581a29b100823280',
    KIT / 'MtTouchSpi.cpp': 'e01fafdb14282ac485b32153383d8f1f83840036fe02e23d4ddb13436918b0ab',
}


def local(tree, relative):
    path = tree / relative
    if path.resolve() != path or any((p / '.git').exists() for p in path.parents if p.is_relative_to(tree)):
        raise SystemExit(f'Expected an exported copy, not a link or checkout: {path}')
    return path


def prepare(tree):
    # tree.assemble normally links drivers and kits back to their checkouts.
    # Never follow those links for edits, including the GOP copy hook.
    for name in ('build/armcpu', 'build/native-legacy-display', CPU / 'ResetGuard.hpp'):
        if local(tree, name).exists():
            raise SystemExit(f'Use a fresh diagnostic tree: {name} already exists')
    for name in ('scripts/build-display-archive.py', 'drivers/GopFramebuffer/NativeLegacyDisplay.cpp'):
        if not local(tree, name).is_file():
            raise SystemExit(f'Missing exported {name}')

    with tempfile.TemporaryDirectory(dir=tree) as work:
        changes = {}
        for relative in (*EXPECTED, Path('scripts/build-arm-driver.py')):
            target = local(tree, relative)
            staged = Path(work) / target.name
            if target.name == 'ResetGuard.hpp':
                shutil.copyfile(HERE / target.name, staged)
            elif target.name == 'MtTouchSpi.cpp':
                # The primary reset implementation must stay byte-for-byte intact.
                staged = target
            else:
                shutil.copy2(target, staged)
                subprocess.run(['patch', '--batch', '--forward', '--fuzz=0', staged,
                                '-i', HERE / (target.stem + '.patch')], cwd=work, check=True)
            if relative in EXPECTED and hashlib.sha256(staged.read_bytes()).hexdigest() != EXPECTED[relative]:
                raise SystemExit(f'Diagnostic source mismatch: {relative}')
            if staged != target:
                changes[target] = staged
        # No exported file is touched until all patches and fingerprints pass.
        for target, staged in changes.items():
            staged.replace(target)
    print(f'Prepared diag1178 in {tree}; rebuild ArmCpu and the display archive from source')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--tree', type=Path, required=True, help='disposable, dereferenced export')
    prepare(parser.parse_args().tree.resolve(strict=True))
