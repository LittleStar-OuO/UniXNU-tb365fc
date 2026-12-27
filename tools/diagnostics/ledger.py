import sys
from pathlib import Path
import re


def parse(text):
    tables = [{}, {}]
    patterns = [r'd2iconmem due=(\d+) pid=(\d+) footprint=(\d+) limit=(\d+)', r'd2iconledger due=(\d+) pid=(\d+) in=(\d+) alt=(\d+) comp=(\d+) ac=(\d+) io=(\d+) pur=(\d+) pc=(\d+) pt=(\d+)']
    for line in text.splitlines():
        for idx, prefix in enumerate(('d2iconmem ', 'd2iconledger ')):
            if prefix not in line:
                continue
            match = re.fullmatch(patterns[idx], line)
            if not match:
                raise ValueError('malformed record')
            due, pid, *values = map(int, match.groups())
            if due not in range(405, 436, 2) or not pid or due in tables[idx]:
                raise ValueError('invalid or duplicate sample')
            tables[idx][due] = pid, values
    mem, ledger = tables
    if not mem or mem.keys() != ledger.keys():
        raise ValueError('unpaired samples')
    rows = []
    for due in sorted(mem):
        pid, (foot, limit) = mem[due]
        other, (internal, alt, comp, ac, io, pur, pc, pt) = ledger[due]
        if pid != other:
            raise ValueError('mixed PID')
        parts = (internal-alt, comp-ac, io, pur+pc, pt)
        rows.append((due, pid, foot, limit, *parts, foot-sum(parts)))
    return rows


if __name__ == '__main__':
    path, = Path(sys.argv[1]).glob('decoded/*/msgbuf.txt')
    rows = parse(path.read_text(errors='replace'))
    print('due pid footprint limit netInternal netCompressed io purgeable pageTable residual (bytes)')
    for row in rows:
        print(*row)
    print('unsampled', sorted(set(range(405,436,2)) - {r[0] for r in rows}))
