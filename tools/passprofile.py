#!/usr/bin/env python3
"""metal3: which of PanVK's passes the GPU's time goes to.

usage: passprofile.py KERNEL_LOG.txt FETCH.txt [WINDOW_S]

KERNEL_LOG.txt is log-area.bin decoded by tools/sweet-log.py; FETCH.txt is the phone's fetch, whose
sweetpanvk-passes*.log sections hold the shim's pass lines (patch-panvk.py 3j, sweet.drm.c sweet_drm_note_pass):

  pass T us vtc 0x... frag 0x... jobs N fb WxH area WxH tile N rts N fmt N load L store S spill P layers N

The kernel (patch 0174, boot-arg sweetmalislow=US) names the chains that took longer than US:

  SWEET MALI: chain 0x... on slot S took X us, from A to B us

Both on mach_absolute_time in us. A chain is the pass whose vertex/tiler (slot 1) or fragment (slot 0) chain starts
at that job, recorded last before the chain began (at most WINDOW_S seconds before; descriptors are reused).
Prints the slow chains grouped by pass shape, busiest first.
"""
import bisect, collections, re, sys

KERNEL = re.compile(r'SWEET MALI: chain (0x[0-9a-f]+) on slot (\d+) took (\d+) us, from (\d+) to (\d+) us')
PASS = re.compile(r'pass (\d+) us vtc (0x[0-9a-f]+|0) frag (0x[0-9a-f]+|0) jobs (\d+) fb (\d+)x(\d+) area (\d+)x(\d+) '
                  r'tile (\d+) rts (\d+) fmt (\d+) load (-?\d+) store (-?\d+) spill (\d) layers (\d+)')
LOADS = {0: 'none', 1: 'clear', 2: 'load'}


def main():
    klog, fetch = sys.argv[1], sys.argv[2]
    window = float(sys.argv[3]) * 1e6 if len(sys.argv) > 3 else 2e6
    chains = []
    for line in open(klog, errors='replace'):
        m = KERNEL.search(line)
        if m:
            chains.append((int(m.group(1), 16), int(m.group(2)), int(m.group(3)), int(m.group(4))))
    by_job = collections.defaultdict(list)          # job address -> [(time, pass)]
    passes = 0
    for line in open(fetch, errors='replace'):
        m = PASS.match(line)
        if not m:
            continue
        passes += 1
        t = int(m.group(1))
        shape = dict(fb=f'{m.group(5)}x{m.group(6)}', area=f'{m.group(7)}x{m.group(8)}', tile=int(m.group(9)),
                     rts=int(m.group(10)), fmt=int(m.group(11)), load=LOADS.get(int(m.group(12)), m.group(12)),
                     store=int(m.group(13)), spill=int(m.group(14)), jobs=int(m.group(4)))
        for job in (m.group(2), m.group(3)):
            if job != '0':
                by_job[int(job, 16)].append((t, shape))
    for v in by_job.values():
        v.sort(key=lambda x: x[0])
    print(f'{len(chains)} slow chains in the kernel log, {passes} pass lines')
    groups = collections.defaultdict(lambda: [0, 0, 0])     # key -> [chains, us, jobs]
    named = 0
    for job, slot, us, start in chains:
        cands = by_job.get(job)
        if not cands:
            continue
        i = bisect.bisect_right([c[0] for c in cands], start) - 1
        if i < 0 or start - cands[i][0] > window:
            continue
        named += 1
        s = cands[i][1]
        key = (('fragment' if slot == 0 else 'vertex/tiler'), s['fb'], s['area'], s['fmt'], s['rts'], s['load'],
               'spill' if s['spill'] else 'first', s['tile'])
        g = groups[key]
        g[0] += 1
        g[1] += us
        g[2] += s['jobs']
    print(f'{named} named ({named * 100 // max(1, len(chains))} %)')
    print(f'{"chains":>6} {"GPU ms":>8} {"avg us":>7} {"jobs":>5}  slot, framebuffer, area, format, targets, load, batch, tile')
    for key, (n, us, jobs) in sorted(groups.items(), key=lambda kv: -kv[1][1])[:40]:
        print(f'{n:6d} {us / 1000:8.1f} {us // n:7d} {jobs // n:5d}  {", ".join(str(k) for k in key)}')
    # all passes by shape (whether slow or not): how many of each the window server made
    shapes = collections.Counter()
    for line in open(fetch, errors='replace'):
        m = PASS.match(line)
        if m:
            shapes[(f'{m.group(5)}x{m.group(6)}', LOADS.get(int(m.group(12)), m.group(12)),
                    'spill' if m.group(14) == '1' else 'first')] += 1
    print('\npasses by framebuffer (all of them):')
    for key, n in shapes.most_common(25):
        print(f'{n:7d}  {", ".join(key)}')


if __name__ == '__main__':
    main()
