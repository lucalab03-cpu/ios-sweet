"""again-restamp.py OLD CACHEDIR STAMP NEW [FORMAT...]: a recall file (mali-metal's again-PROGRAM) with each shader as the cache has it now, for the driver of STAMP"""
import struct,sys,os
from blake3 import blake3
old,cache,stamp,new=sys.argv[1:5]; d=open(old,'rb').read(); stamp=int(stamp,0)
assert d[:8]==b'mmagain1'; out=bytearray(d[:20]+struct.pack('<I',stamp)); at=24; n=same=changed=gone=0; rec=[]
while at+16<=len(d):
    k,z=struct.unpack_from('<2I',d,at); s=d[at+8:at+16]; c=d[at+16:at+16+z]
    if len(c)<z or blake3(c).digest()[:8]!=s: break
    at+=16+z; rec.append((k,c))
# (a key twice: the later one holds)
last={c[:32]:i for i,(k,c) in enumerate(rec) if k==1}
for i,(k,c) in enumerate(rec):
    if k==1:
        if last[c[:32]]!=i: continue
        p=os.path.join(cache,c[:32].hex()+'.bin')
        if not os.path.exists(p): gone+=1; continue
        b=open(p,'rb').read()
        if b.endswith(c[32:]): same+=1
        else:
            # the .bin: a header, then what the record holds after its key
            h=88; assert b[:8]==b"mmshade1"
            c=c[:32]+b[h:]; changed+=1
    out+=struct.pack('<2I',k,len(c))+blake3(c).digest()[:8]+c; n+=1
open(new,'wb').write(out); print(len(rec),'records; kept',n,': same',same,'changed',changed,'not in the cache',gone,len(out),'bytes')
