import sys
from pathlib import Path
import re

names = ['Preferences', 'SpringBoard', 'backboardd', 'WidgetRenderer', 'chronod', 'iconservicesagent']
row = re.compile(r'd2life sec=(\d+) k=([0-5]) i=([0-9]|[1-5][0-9]|6[0-3]) t=(\d+) pid=(\d+) event=([1-9]) status=([0-9a-fA-F]+) ns=(\d+) code=([0-9a-fA-F]+)')
total = re.compile(r'd2life-count sec=(\d+) k=([0-5]) seen=(\d+) saved=(\d+) overflow=(\d+)')


def parse(text):
    records, counts = {}, {}
    for line in text.splitlines():
        if 'd2life' not in line:
            continue
        match = row.fullmatch(line) or total.fullmatch(line)
        if not match:
            raise ValueError('damaged lifecycle line')
        sec, kind, *fields = match.groups()
        key = int(sec), int(kind)
        if match.re is total:
            if key in counts:
                raise ValueError('duplicate summary')
            counts[key] = tuple(map(int, fields))
        else:
            i, stamp, pid, event, status, ns, code = fields
            group = records.setdefault(key, {})
            if int(i) in group:
                raise ValueError('duplicate event')
            group[int(i)] = (int(stamp), int(pid), int(event), int(status,16), int(ns), int(code,16))
    if not counts or set(records) - set(counts):
        raise ValueError('missing report')
    for sec in sorted({s for s,k in counts}):
        if sec < 560 or any((sec,k) not in counts for k in range(6)):
            raise ValueError('incomplete report')
        for k in range(6):
            seen, saved, overflow = counts[sec,k]
            group = records.get((sec,k), {})
            if saved != min(seen,64) or overflow != seen-saved or sorted(group) != list(range(saved)):
                raise ValueError(f'incomplete events {sec} {k}')
    return counts, records


if __name__ == '__main__':
    path, = Path(sys.argv[1]).glob('decoded/*/msgbuf.txt')
    text = path.read_text(errors='replace')
    counts, records = parse(text)
    for key in sorted(counts):
        print(key[0], names[key[1]], 'seen/saved/overflow', counts[key])
        for stamp, pid, event, status, ns, code in sorted(records.get(key, {}).values()):
            print(stamp/1e6, pid, {1:'exec',2:'exit',3:'path',4:'activation-return',5:'plist-open',6:'memory',7:'alloc',8:'handoff',9:'free-request'}[event], hex(status), ns, hex(code))
    print([line for line in text.splitlines() if line.startswith('d2wg ') and ' kind=4 ' in line][-2:])
