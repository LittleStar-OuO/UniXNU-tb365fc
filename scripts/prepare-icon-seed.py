#!/usr/bin/env python3
"""Create a separate diagnostic RAM disk without the icon agent disable override."""
import argparse
import hashlib
from pathlib import Path
import plistlib


SEED = '06262c5cf0e7298d835cd4e652f44ddc21bde53cea3c8a2fd7cf092acbf595a9'
POLICY = '38deffa65bc95ce2fd18fa2f2d3413737d21c34478ee91c38a615ec58cb60b4f'
AGENT = 'com.apple.iconservices.iconservicesagent'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('seed', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    data = args.seed.read_bytes()
    if hashlib.sha256(data).hexdigest() != SEED:
        parser.error('expected the verified diagnostic DBRDISK1 seed')
    # This extent was verified by reading /db/com.apple.xpc.launchd/disabled.plist via APFS.
    policy = data[921712:922274]
    entry = f'\t<key>{AGENT}</key>\n\t<true/>\n'.encode()
    if hashlib.sha256(policy).hexdigest() != POLICY or policy.count(entry) != 1:
        parser.error('unexpected launch policy extent')
    expected = plistlib.loads(policy)
    if expected.pop(AGENT) is not True:
        parser.error('icon agent is not disabled')
    updated = policy.replace(entry, b' ' * len(entry))
    if plistlib.loads(updated) != expected:
        parser.error('unrelated policy change')
    result = data[:921712] + updated + data[922274:]
    with args.output.open('xb') as stream:
        stream.write(result)
    print(hashlib.sha256(result).hexdigest())


if __name__ == '__main__':
    main()
