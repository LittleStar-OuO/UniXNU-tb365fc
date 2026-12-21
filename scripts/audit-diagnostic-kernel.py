#!/usr/bin/env python3
"""Check linked TB365FC diagnostic call sites and their prelinked instruction bytes offline."""
import argparse
from pathlib import Path
import re
import struct
import subprocess


CHECKS = {
    '_reset_vector': (r'and\s+x0, x15, #0xffff\b', 1),
    '_kprintf': (r'bl\s+\S+ <_native_boot_log_vput>', 1),
    '_bsd_init': (r'bl\s+\S+ <_sheng_pmgr_run>', 1),
    '_native_gpu_addon_prepare': (r'bl\s+\S+ <_native_ufs_read_gpu_addon>', 2),
    '__ZN9NativeUfs9startRootEP9IOService': (r'bl\s+\S+ <_native_boot_log_start>', 1),
    '_tb365fc_reset_remaining': (r'mrs\s+x\d+, CNTVCT_EL0', 1),
    '__ZN6ArmCpu5startEP9IOService': (r'mov\s+w\d+, #0x2ee\b', 1),
    '__ZN6ArmCpu9interruptEv': (r'mov\s+w\d+, #0x1209\b', 1),
    '__ZL19scanoutSampleThreadPvi': (r'mov\s+w\d+, #0x1209\b', 1),
    '__ZL8lateLoopPvi': (r'mov\s+w\d+, #0x1209\b', 1),
    '_PE_create_console': (r'bl\s+\S+ <_SecureDTLookupEntry>', 1),
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--tree', type=Path, required=True)
    args = parser.parse_args()
    linked = args.tree / 'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/mach.development.bcm2837.unstripped'
    data = (args.tree.parent / 'kernel/kernel.macho').read_bytes()
    segments = []
    pos = 32
    for _ in range(struct.unpack_from('<I', data, 16)[0]):
        command, size = struct.unpack_from('<II', data, pos)
        if command == 25:
            segments.append(struct.unpack_from('<4Q', data, pos + 24))
        pos += size
    text = subprocess.check_output(['llvm-objdump-19', '-d', '--disassemble-symbols=' + ','.join(CHECKS), linked], text=True)
    counts = dict.fromkeys(CHECKS, 0)
    counters = {'__ZN6ArmCpu5startEP9IOService', '__ZN6ArmCpu9interruptEv'}
    current = None
    for line in text.splitlines():
        symbol = re.match(r'^[0-9a-f]+ <(.+)>:$', line)
        if symbol:
            current = symbol[1]
        if current == '_PE_create_console' and '#0x3c0f,' in line:
            raise SystemExit('BCM2837 panic address in console setup')
        counter = current in counters and re.search(r'mrs\s+x\d+, CNTVCT_EL0', line)
        if not counter and (current not in CHECKS or not re.search(CHECKS[current][0], line)):
            continue
        address, word = line.split()[:2]
        va = int(address.rstrip(':'), 16)
        for base, _, offset, length in segments:
            if base <= va and va + 4 <= base + length:
                if struct.unpack_from('<I', data, offset + va - base)[0] != int(word, 16):
                    raise SystemExit(f'prelink changed {current} at {address}')
                break
        else:
            raise SystemExit(f'unmapped instruction: {address}')
        if counter:
            counters.remove(current)
        else:
            counts[current] += 1
    missing = [key for key, (_, minimum) in CHECKS.items() if counts[key] < minimum]
    missing.extend(key + ': CNTVCT_EL0' for key in sorted(counters))
    if missing:
        raise SystemExit('missing diagnostic instructions: ' + ', '.join(missing))
    print(f'{len(counts)} functions, {sum(counts.values()) + 2} instruction matches; not a hardware recovery test')


if __name__ == '__main__':
    main()
