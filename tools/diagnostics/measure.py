from pathlib import Path
import re, sys


def measure(s):
    rows = re.findall(r'gop-sum pid=(\d+) due=620 phase=(\d+) n=(\d+) changed=(\d+) mismatch=(\d+) points=(\d+) stable=(\d+) old=(\d+) black=(\d+) partial=(\d+) skipped=(\d+)$', s, re.M)
    if sorted(r[1] for r in rows) != list('0123') or len({r[0] for r in rows}) != 1:
        raise ValueError('missing phase, duplicate or mixed PID')
    counts = [sum(map(int, column)) for column in list(zip(*rows))[2:]]
    boxes = re.findall(r'^d2box i=(\d+) n=(\d+) rgb=[a-f0-9]+ same=\d+ white=(\d+) lo=\d+ hi=\d+$', s, re.M)
    if [(int(i),int(n)) for i,n,w in boxes] != list(enumerate([30976,32384,186368,74240,200448]))*3:
        raise ValueError('incomplete box evidence')
    white = [sum(n == w for _,n,w in boxes[j:j+5]) for j in (0,5,10)]
    black = re.findall(r'gop-grid seq=(\d+) diff=0 bands=00000000 srcBlack=ffffffff dstBlack=ffffffff', s)
    return dict(zip('sampled changed mismatch points stable old black partial skipped'.split(),counts),white=white,retained_black_pairs=black,transfer=s.count('site=transfer-target'),vk13=s.count('VkResultCode(-13)'),fetch=s.count('an input attachment the pass does not read'),refused=s.count('command buffer refused'))


def read(root):
    path, = root.glob('decoded/*/msgbuf.txt')
    return path.read_text(errors='replace')


if __name__ == '__main__':
    for arg in sys.argv[1:]:
        print(arg,measure(read(Path(arg))))
