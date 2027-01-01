"""again-union.py OLD NEW OUT : two recall files (again-PROGRAM) of the same driver in one"""
import struct,sys
from blake3 import blake3
def rd(f):
    d=open(f,'rb').read(); at=24; r=[]
    while at+16<=len(d):
        k,z=struct.unpack_from('<2I',d,at); s=d[at+8:at+16]; c=d[at+16:at+16+z]
        if len(c)<z or blake3(c).digest()[:8]!=s: break
        r.append((k,s,c)); at+=16+z
    return d[:24],r
h,a=rd(sys.argv[1]); h2,b=rd(sys.argv[2]); assert h[:20]==h2[:20]
ka={(k,c[:32]) for k,s,c in a}; out=bytearray(h); add=[x for x in b if (x[0],x[2][:32]) not in ka]
kb={(k,c[:32]) for k,s,c in b}; print(len(a),'old,',len(b),'new; only new',len(add),'only old',sum((k,c[:32]) not in kb for k,s,c in a), {k:sum(x[0]==k for x in add) for k in(1,2,3)})
for k,s,c in a+add: out+=struct.pack('<2I',k,len(c))+s+c
open(sys.argv[3],'wb').write(out)
