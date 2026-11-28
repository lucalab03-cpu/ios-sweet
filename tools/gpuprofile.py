#!/usr/bin/env python3
"""What the chains the kernel finds slow are drawing into, and for how long.

usage: gpuprofile.py FETCH.txt [MORE.txt ...]

Two logs, one join. The shim (glchain=1 in /var/sweet/glargs) writes a line for every SUBMIT into
/var/tmp/sweetdrm-chains.log:

    jc 0xffffffe0a1b2c3d4 1234567 us fragment draws 41..47 frame 812 fb 0 tex 7 828x1792 texture

and the kernel (0172, boot-arg sweetmalislow=US or its default) writes the chains that took longer than its threshold:

    SweetMali: chain 0xffffffe0a1b2c3d4 on slot 0 took 24119 us

The chain's address is the join: the shim sends it, the kernel charges the time to it.  A buffer is reused, so the
same address can carry different tags over a boot -- the summary says, for each address, how many different tags were
seen: one, and the attribution is exact; several, and the dominant one is printed with a "?" to show it is a guess.

What comes out: how much of the slow time goes to each target (framebuffer, texture, size, surface or texture), and
therefore which one to make cheaper.  Nothing here reads the phone or changes anything: it only reads a fetch.
"""
import collections
import re
import sys

SHIM = re.compile(r'jc (0x[0-9a-fA-F]+) (\d+) us (\S+) draws (\d+)\.\.(\d+) (.*)$')
SHIM_OLD = re.compile(r'jc (0x[0-9a-fA-F]+) (\S+) (frame .*)$')
KERNEL = re.compile(r'(?:SWEET MALI|SweetMali): chain (0x[0-9a-fA-F]+) on slot (\d+) took (\d+) us')

def target_of(tag):
    """The tag without the frame number: the same target across frames is one line in the summary."""
    return re.sub(r'^frame \d+ ', '', tag)

def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    tags = collections.defaultdict(collections.Counter)     # address -> tag -> submits
    times = collections.defaultdict(list)                   # address -> times the shim logged it at
    shim_lines = 0
    slow = []                                               # (address, slot, us)
    for path in argv[1:]:
        with open(path, 'rb') as f:
            for raw in f:
                line = raw.decode('utf-8', 'replace').rstrip('\r\n')
                m = SHIM.match(line)
                if m:
                    address, at, kind, first, last, tag = m.groups()
                    tags[address][target_of(tag)] += 1
                    times[address].append(int(at))
                    shim_lines += 1
                    continue
                m = SHIM_OLD.match(line)
                if m:
                    address, kind, tag = m.groups()
                    tags[address][target_of(tag)] += 1
                    shim_lines += 1
                    continue
                m = KERNEL.match(line)
                if m:
                    slow.append((m.group(1), int(m.group(2)), int(m.group(3))))
    if shim_lines == 0:
        print('no "jc" lines: was glchain=1 in /var/sweet/glargs, and did the fetch take /var/tmp/sweetdrm-chains.log?')
        return 1
    per_target = collections.defaultdict(lambda: [0, 0, 0])   # target -> [chains, us, longest]
    unknown = 0
    guessed = 0
    for address, slot, us in slow:
        seen = tags.get(address)
        if not seen:
            unknown += 1
            continue
        tag, count = seen.most_common(1)[0]
        if len(seen) > 1:
            guessed += 1
            tag += ' ?'
        entry = per_target[tag]
        entry[0] += 1
        entry[1] += us
        entry[2] = max(entry[2], us)
    total = sum(us for _, _, us in slow)
    print('%d SUBMITs tagged, %d chains the kernel found slow (%.1f ms in all, longest %.1f ms)'
          % (shim_lines, len(slow), total / 1000.0, max([us for _, _, us in slow], default=0) / 1000.0))
    if unknown:
        print('%d slow chains have no tag (a boot without glchain=1, or a process that did not load the shim)' % unknown)
    if guessed:
        print('%d slow chains name an address seen with more than one tag: the commonest is printed with " ?"' % guessed)
    print()
    print('%-52s %6s %10s %10s %10s %6s' % ('target', 'chains', 'total ms', 'mean ms', 'max ms', 'share'))
    for tag, (chains, us, longest) in sorted(per_target.items(), key=lambda kv: -kv[1][1]):
        print('%-52s %6d %10.1f %10.1f %10.1f %5.1f%%'
              % (tag[:52], chains, us / 1000.0, us / 1000.0 / chains, longest / 1000.0,
                 100.0 * us / total if total else 0.0))
    return 0

if __name__ == '__main__':
    sys.exit(main(sys.argv))
