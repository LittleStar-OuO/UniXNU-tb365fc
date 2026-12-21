#!/usr/bin/env python3
"""Offline TB365FC vendor_boot v4 packaging and readback. No device operations."""
import argparse
from hashlib import sha256
from pathlib import Path
import subprocess
import sys
import tempfile
import tomllib

BOARD = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(BOARD / 'tools'))
from unpack_boot_image import parse_vendor_boot

DTB_SHA = '41809e82b497f13aae1111e3293892f0334f8e9873a879874b537e1337e51674'
CMDLINE = 'bootopt=64S3,32N2,64N2'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('uefi', 'payload', 'dtb', 'kernel', 'trust', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    args = parser.parse_args()
    if args.output.exists() or args.output.is_symlink():
        parser.error('output already exists')
    for path in (args.payload, args.dtb, args.kernel, args.trust):
        if not path.is_file() or not 0 < path.stat().st_size <= 67108864:
            parser.error(f'invalid input: {path}')
    if args.payload.stat().st_size != 62 * 1024 * 1024:
        parser.error('expected a 62 MiB FAT volume')
    dtb = args.dtb.read_bytes()
    if sha256(dtb).hexdigest() != DTB_SHA:
        parser.error('not the measured vendor DTB')
    with tempfile.TemporaryDirectory(dir=args.output.parent) as directory:
        work = Path(directory)

        def extract(name):
            dest = work / Path(name).name
            subprocess.run(['mcopy', '-i', args.payload, '::/EFI/UniXNU/' + name, dest], check=True)
            return dest.read_bytes()

        config = tomllib.loads(extract('unixnu.toml').decode())
        entries = [e for e in config['entry'] if e.get('type') == 'xnu']
        if len(entries) != 1 or entries[0].get('path') != 'Payloads/kernel.macho':
            parser.error('expected one diagnostic kernel entry')
        words = entries[0]['args'].split()
        for key, value in [('touch', '4'), ('auto-bcb-delay', '600'), ('auto-mode', '3')]:
            if [arg for arg in words if arg.partition('=')[0] == key] != [key + '=' + value]:
                parser.error(f'missing or conflicting reset argument: {key}')
        for suffix, path in [('', args.kernel), ('.trustcache', args.trust)]:
            if extract('Payloads/kernel.macho' + suffix) != path.read_bytes():
                parser.error(f'payload differs from {path}')
        if not extract('Payloads/kernel.macho.adt'):
            parser.error('empty ADT')
        image = work / 'candidate.img'
        subprocess.run([sys.executable, '-I', args.uefi / 'Resources/Scripts/mkbootimg.py',
                        '--vendor_boot', image, '--vendor_ramdisk', args.payload, '--dtb', args.dtb,
                        '--vendor_cmdline', CMDLINE, '--base', '0', '--kernel_offset', '0x40000000',
                        '--ramdisk_offset', '0x66F00000', '--tags_offset', '0x47C80000',
                        '--dtb_offset', '0x47C80000', '--pagesize', '4096', '--header_version', '4'], check=True)
        if image.stat().st_size > 67108864:
            parser.error('vendor_boot exceeds 64 MiB')
        data = image.read_bytes()
        header = parse_vendor_boot(data)
        expected = dict(magic='VNDRBOOT', header_version=4, page_size=4096, header_size=2128,
                        kernel_addr=0x40000000, ramdisk_addr=0x66F00000, tags_addr=0x47C80000,
                        dtb_addr=0x47C80000, cmdline=CMDLINE, vendor_ramdisk_table_entry_num=1,
                        vendor_ramdisk_table_size=108, vendor_ramdisk_table_entry_size=108, bootconfig_size=0)
        for key, value in expected.items():
            if header[key] != value:
                parser.error(f'invalid generated field: {key}')
        for name, original in [('vendor_ramdisk', args.payload.read_bytes()), ('dtb', dtb)]:
            part = header['payloads'][name]
            start = part['offset']
            if data[start:start + part['size']] != original:
                parser.error(f'{name} readback differs')
        with args.output.open('xb') as stream:
            stream.write(data)
        print('Offline packaging only:', len(data), sha256(data).hexdigest())


if __name__ == '__main__':
    main()
