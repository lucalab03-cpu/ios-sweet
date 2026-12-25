#!/usr/bin/env python3
"""journal-cross.py ca|rb JOURNAL... > JOURNAL     More pipelines for the ready-made shader cache (cache.sh) than the journals hold.

A journal (SWEET_MTL2_LOG_PIPELINES=1: m2v-cache/u<user>/pipelines.log) holds what one run asked for. The colour attachments' formats
are part of a shader's key, and the same layer is drawn into another format for another screen or widget: each pipeline once, and
once more for every other format that iOS uses.
  ca   Core Animation's: colour 0 in the four formats of the screen and of the layers behind it; and each layer with every way of
       using its image that the journals show (fc_image_function0, 1: blend modes, luminance, one channel ...)
  rb   RenderBox's: its first function constant holds the format too (a word with the format in the low ten bits, a word whose bits 0xc
       go with it), and colour 2 follows colour 0
Left out: the two frameworks' general pipelines (VfxXgh, uber_vertex), which nobody has seen drawn on this GPU yet.
"""
import re
import struct
import sys
mode=sys.argv[1]; out=[]; seen=set()
def emit(l):
    k=l.split(' label=',1)[1].rsplit('|',1)[0]
    if k in seen: return
    seen.add(k); out.append(l)
S=[];R=[];K=[]
for p in sys.argv[2:]:
    for l in open(p,errors='replace'):
        l=l.rstrip('\n')
        if l[:2]=='S ': S.append(l)
        elif l[:2]=='K ': K.append(l)
        elif l[:2]=='R ' and ' label=' in l and l.count('|')>=3: R.append(l)
gen=('VfxXgh','uber_vertex')
R=[l for l in R if not any(' v '+g+' ' in l for g in gen)]
for l in R: emit(l)
n0=len(out)
CA=(80,550,554,115)
# RenderBox: (format of colour 0, of colour 2, the state word's two bits 0xc)
RB=[(115,115,0xc),(25,115,0xc),(550,550,4),(542,80,0)]+[(f,g,b) for f in (80,70,94) for g in (f,115) for b in (0,4)]
extra=[]
def c0(l): return int(re.search(r' c0=(\d+):',l)[1])
if mode=='ca':
    for l in R:
        m=re.search(r' c0=(\d+):',l)
        if not m or int(m[1]) not in CA: continue
        for f in CA:
            if f!=int(m[1]): emit(l.replace(m[0],f' c0={f}:',1))
    # fixed_frag_lph_cph's image functions (what a layer's blend mode does with its texture) are one number of its own: each with each layer
    alias={}
    for l in S:
        m=re.search(r' name=(\S+)->(\S+) k=(.*?)( \||$)',l)
        if m: alias[m[2]]=(m[1],m[3])
    im=[re.compile(r'(fc_image_function%d:49:)([0-9a-f]{2})'%i) for i in (0,1)]
    kinds=[{m[2] for l in R for m in im[i].finditer(l)} for i in (0,1)]
    made=set()
    for l in list(out):
        m=re.search(r' c0=(\d+):.*? \| f (\S+) .*?fc_image_count:49:0([12]) ',l)
        if not m or m[2] not in alias or int(m[1]) not in CA: continue
        base,k=alias[m[2]]
        for i in range(int(m[3])):
            for n in sorted(kinds[i]-{im[i].search(l)[2]}):
                new=f'{m[2]}_i{i}{n}'
                if len(new)>95: continue
                if new not in made:
                    made.add(new); extra.append(f'S t=0 us=0 ok=1 name={base}->{new} k={im[i].sub(lambda x:x[1]+n,k)} | x')
                emit(im[i].sub(lambda x:x[1]+n,l).replace(f'| f {m[2]} ',f'| f {new} ',1))
else:
    aliases={}
    for l in S:
        m=re.search(r' name=(\S+)->(\S+) k=(.*?)( \||$)',l)
        if m: aliases[m[2]]=(m[1],m[3])
    made=set(); rx=re.compile(r'#0:36:([0-9a-f]{16})([0-9a-f]{8})([0-9a-f]{8})')
    for l in R:
        m=re.search(r' c0=(\d+):(\S+) c1=(\S+) c2=(\d+):(\S+) \| v (\S+) (.*?) ?\| f (\S+)(.*?) \|',l)
        if not m: continue
        consts=rx.findall(l)
        if not consts or any((int.from_bytes(bytes.fromhex(c[1]),'little')&0x3ff)!=int(m[1]) for c in consts): continue
        head=l[:m.start()]
        for f0,f2,b in RB:
            if f0==int(m[1]): continue
            def sub(x):
                w=int.from_bytes(bytes.fromhex(x[2]),'little')&~0x3ff|f0; e=int.from_bytes(bytes.fromhex(x[3]),'little')&~0xc|b
                return '#0:36:'+x[1]+w.to_bytes(4,'little').hex()+e.to_bytes(4,'little').hex()
            tag=f'_{f0}_{f2}_{b}'
            def fn(name,k):
                base=aliases.get(name,(name,''))[0]; nk=rx.sub(sub,k)
                if base==name: return name,nk
                new=name+tag
                if new not in made:
                    made.add(new); kk=rx.sub(sub,aliases[name][1])
                    extra.append(f'S t=0 us=0 ok=1 name={base}->{new} k={kk} | x')
                return new,nk
            v,vk=fn(m[6],m[7]); f,fk=fn(m[8],m[9])
            emit(f'{head} c0={f0}:{m[2]} c1={m[3]} c2={f2}:{m[5]} | v {v} {vk} | f {f}{fk} | x')
for l in S+extra+K+out: print(l)
print(mode,'journal pipelines',n0,'crossed',len(out)-n0,'kernels',len(set(k.split(' ',4)[-1] for k in K)),file=sys.stderr)
