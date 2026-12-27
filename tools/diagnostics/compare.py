from pathlib import Path
import re
import sys
from PIL import Image, ImageChops


def analyze(root):
    paths = list(root.glob('decoded/*/msgbuf.txt'))
    if len(paths) != 1:
        raise SystemExit('Expected one decoded boot')
    text = paths[0].read_text(errors='replace')
    print(root.name, paths[0].parent.name)
    jobs = re.findall(r'^d2wg sec=(\d+) kind=(\d+) .*?done=(\d+) fail=(\d+)$',text,re.M)
    if jobs:
        stamp = max(int(row[0]) for row in jobs)
        latest = [(int(k), int(n), int(e)) for t,k,n,e in jobs if int(t)==stamp]
        if sorted(k for k,n,e in latest) != list(range(6)):
            raise SystemExit('Incomplete or duplicate job snapshot')
        print('jobs time/done/fail',stamp,sum(n for k,n,e in latest),sum(e for k,n,e in latest),latest)
    for l in text.splitlines():
        if l.startswith(('d2display ', 'd2xclean ', 'd2irqguard ', 'd2failcount ')) or 'bundle loaded in Preferences' in l or 'gop-sum ' in l and 'due=620 ' in l:
            print(l[:175])
    summary = re.findall(r'gop-sum pid=(\d+) due=620 phase=(\d+) n=(\d+) .*?partial=(\d+) skipped=(\d+)',text)
    if len(set(t[0] for t in summary)) != 1 or sorted(t[1] for t in summary) != list('0123'):
        raise SystemExit('Incomplete or ambiguous display snapshot')
    print('sample count',sum(int(t[2]) for t in summary))
    boxes = re.findall(r'^d2box i=(\d+) n=(\d+) rgb=([a-f\d]+) same=(\d+) white=(\d+) lo=(\d+) hi=(\d+)$',text,re.M)
    if [int(b[0]) for b in boxes] != list(range(5))*3:
        raise SystemExit('Incomplete box set')
    palette='ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_'
    images=[]
    for i,name in enumerate(('gray','back','again')):
        rows=re.findall(r'^d2'+name+r' (\d+) ([A-Za-z0-9_-]{100})$',text,re.M)
        grid={int(k):v for k,v in rows}
        if len(rows)!=360 or set(grid)!=set(range(360)):
            raise SystemExit('Missing or duplicate row: '+name)
        images.append(Image.frombytes('L',(200,180),bytes(palette.index(c)*255//63 for j in range(360) for c in grid[j])))
        print(name,'white/total',[(int(b[4]),int(b[1])) for b in boxes[i*5:i*5+5]])
    return images


runs=[analyze(Path(name)) for name in sys.argv[1:]]
if len(runs)==2:
    canvas=Image.new('L',(604,362),90)
    for j,images in enumerate(runs):
        for i,im in enumerate(images):
            canvas.paste(im,(202*i,182*j))
    for a,b in zip(*runs):
        print('changed preview pixels',36000-ImageChops.difference(a,b).histogram()[0])
    with (Path(sys.argv[2])/'comparison.png').open('xb') as f:
        canvas.resize((1208,724),Image.Resampling.NEAREST).save(f,format='PNG')
