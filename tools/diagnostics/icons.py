from pathlib import Path
import re,sys
if len(sys.argv) < 4: raise SystemExit('icons.py NORMAL.bin PLACEHOLDER.bin SAMPLE.bin ...')
def crops(f):
 b=f.read_bytes();assert len(b)==33554432 and b[:8]==b'SHLOG001';s=b[4096:528384].decode(errors='replace');rows=re.findall(r'd2back (\d+) ([A-Za-z0-9_-]{100})',s);grid={int(i):v for i,v in rows};assert len(rows)==360 and set(grid)==set(range(360));data=''.join(grid[i] for i in range(360));return [''.join(data[200*y+x:200*y+x+17] for y in range(112,129)) for x in (110,148)]
a=crops(Path(sys.argv[1]));b=crops(Path(sys.argv[2]))
for f in sys.argv[3:]:
 c=crops(Path(f));print(Path(f).parent.name, 'changed vs 1168 and 1191', [[sum(u!=v for u,v in zip(x,y)) for x,y in zip(c,ref)] for ref in (a,b)])
