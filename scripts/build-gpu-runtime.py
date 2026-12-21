#!/usr/bin/env python3
"""Package a staged Metal runtime and matching owner trust bundle offline."""
import argparse
import hashlib
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--runtime', type=Path, required=True)
    parser.add_argument('--original-trust', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    tools = Path(__file__).resolve().parents[1] / 'gpu'
    root = args.runtime.resolve(strict=True)
    plugin = root / 'NativeMaliMetal.bundle'
    binaries = [root / name for name in ('mali-vk-probe', 'libvulkan_panfrost.dylib', 'ngpu-init')]
    binaries += [plugin / 'NativeMaliMetal', *sorted(plugin.rglob('*.dylib'))]
    for file in [*binaries, plugin / 'Info.plist', plugin / 'libvulkan_panfrost.dylib']:
        if not file.is_file() or file.resolve() != file:
            parser.error(f'missing or linked input: {file}')
    if any(p.is_symlink() for p in plugin.rglob('*')):
        parser.error('the plugin must be a materialized directory')
    output = args.output.absolute()
    if output.exists() or output.is_symlink() or output.resolve().is_relative_to(root):
        parser.error('choose a new output directory outside the runtime')
    with tempfile.TemporaryDirectory(dir=output.parent) as work:
        stage = Path(work) / 'runtime'
        stage.mkdir()
        addon = stage / 'NativeMali.gpuaddon'
        trust = stage / 'native-mali-trust.bundle'
        subprocess.run([sys.executable, '-I', tools / 'make-native-gpu-addon.py', addon, root], check=True)
        if addon.stat().st_size > (2613248 - 2605056) * 4096:
            parser.error('GPU addon exceeds the area before the diagnostic log')
        subprocess.run([sys.executable, '-I', tools / 'make-native-trust-bundle.py',
                        args.original_trust, trust, *binaries], check=True)
        (stage / 'SHA256SUMS').write_text(''.join(
            f'{hashlib.sha256(file.read_bytes()).hexdigest()}  {file.name}\n' for file in (addon, trust)))
        stage.rename(output)


if __name__ == '__main__':
    main()
