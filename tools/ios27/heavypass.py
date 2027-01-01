"""heavypass.py LOG : what each "heavy pass" of the window server in the driver's log (mtl2) draws, in layers (a whole target = 1). After a function's
name: + blended, r rounded or clipped, >1 into the second target (the group's)."""
import re,collections,sys
P=collections.OrderedDict()
for l in open(sys.argv[1],errors='replace'):
    m=re.search(r'(heavy pass \d+), (\d+)x(\d+), ([\d.]+) ms: (.*)',l)
    if m and 'backboardd' in l: P.setdefault((m[1],int(m[2]),int(m[3]),float(m[4])),[]).extend(m[5].split('; '))
for k,d in P.items():
    w=k[1]*k[2]; c=collections.Counter(); n=collections.Counter()
    for s in d:
        m=re.match(r'(\S+?)(\+?)(r?)(>\S*)? ?([\d.]+) ([\d.-]+),([\d.-]+)-([\d.-]+),([\d.-]+)',s)
        if not m: c['?'+s[:40]]+=0; continue
        x0,y0,x1,y1=[float(m[i]) for i in(6,7,8,9)]
        a=max(0,x1-x0)*max(0,y1-y0)/w; key=(m[1],m[2],m[3],m[4] or ''); c[key]+=a; n[key]+=1
    print(k,'draws',len(d),'layers',round(sum(c.values()),2))
    for q,a in c.most_common(9): print('   ',q,round(a,2),n[q])
