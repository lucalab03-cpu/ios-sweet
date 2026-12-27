#!/usr/bin/env python3
"""prof.py LOG SYMC KERNEL [MTL2.LOG DYLIB]    the "SWEET PROF" lines of a kernel log (0238), by function

Every window's places in the code are added up and named: the shared cache's by csym.py (SYMC: the cache's folder), the kernel's by its symbols, our driver's (user
code outside the cache) by DYLIB (the unstripped one) at the address each program says in MTL2.LOG."""
import bisect
import collections
import os
import re
import subprocess
import sys

log, symc, kernel = sys.argv[1:4]
nm = lambda f: sorted((int(l.split()[0], 16), l.split()[-1]) for l in subprocess.run(['llvm-nm-18', '-n', f], capture_output=True, text=True).stdout.splitlines()  # noqa: E731
                      if re.match(r'^[0-9a-f]{16} [tTsS] ', l))
base = {}
if len(sys.argv) > 5:
    for l in open(sys.argv[4], errors='replace'):
        m = re.search(r'MTL2\[(\d+) (\S+)\].*libmali_metal\.dylib at (0x[0-9a-f]+)', l)
        if m:
            base[int(m[1])] = int(m[3], 16)
    driver = nm(sys.argv[5])
callers, places, windows, samples, slide, period = collections.Counter(), collections.Counter(), 0, 0, 0, 0
for l in open(log, errors='replace'):
    m = re.search(r'SWEET PROF: (\d+) samples of (\d+) us .* the interface\'s (\d+), (\d+) of them outside the kernel; slide (0x)?([0-9a-f]+)', l)
    if m:
        windows, samples, period, slide = windows + 1, samples + int(m[3]), int(m[2]), int(m[6], 16)
    if 'SWEET PROF pcs:' in l:
        for k, pid, pc, n in re.findall(r' ([uk])(\d+):([0-9a-f]+):(\d+)', l):
            pc = int(pc, 16)
            if k == 'k' and pc & 3 > 1:     # sweet_prof.c: the second and third caller of where interrupts came back on
                callers[(int(pid), pc)] += int(n)
                continue
            places[(k, int(pid), pc if k == 'k' else pc - slide if 0x180000000 <= pc - slide < 0x400000000 else pc)] += int(n)
listed = sum(places.values())
kernel_symbols = nm(kernel)
cache = sorted({pc for k, _, pc in places if k == 'u' and pc >= 0x180000000})
names = {}
for i in range(0, len(cache), 400):
    out = subprocess.run([sys.executable, '-I', os.path.join(os.path.dirname(os.path.abspath(__file__)), 'csym.py'), symc, 'at'] + [hex(a + 32) for a in cache[i:i + 400]],
                         capture_output=True, text=True).stdout
    for l in out.strip().split('\n'):
        a, rest = l.split(' ', 1)
        names[int(a, 16) - 32] = re.sub(r'\s*\+0x[0-9a-f]+$', '', rest)


def at(table, a):
    i = bisect.bisect_right(table, (a, '\xff')) - 1
    return table[i][1] if i >= 0 else '?'


by, whole = collections.Counter(), collections.Counter()
for (k, pid, pc), n in places.items():
    if k == 'k':
        name = 'kernel ' + at(kernel_symbols, pc - 5 if pc & 3 else pc + 32)
    elif pc >= 0x180000000:
        name = names.get(pc, hex(pc))
    elif pid in base and base[pid] <= pc < base[pid] + 0x1000000:
        name = 'our driver ' + at(driver, pc + 32 - base[pid])
    else:
        name = 'elsewhere %#x' % pc
    by[(pid, name)] += n
    whole[(pid, name.split(' ')[0])] += n
print(f'{windows} windows, {samples} samples of {period} us of the interface, {listed} of them in the lists')
for (pid, name), n in whole.most_common(14):
    print('%5.1f %%  %d %s' % (100 * n / max(listed, 1), pid, name))
print()
for (pid, name), n in by.most_common(60):
    print('%5.1f %%  %d %s' % (100 * n / max(listed, 1), pid, name))
above = collections.Counter()
for (pid, pc), n in callers.items():
    above[(pid, pc & 3, at(kernel_symbols, (pc & ~3) - 4))] += n
for level in 2, 3:
    print('\nthe kernel, caller %d:' % level)
    for (pid, _, name), n in [x for x in above.most_common() if x[0][1] == level][:16]:
        print('%5.1f %%  %d %s' % (100 * n / max(listed, 1), pid, name))
