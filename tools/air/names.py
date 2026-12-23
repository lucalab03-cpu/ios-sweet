#!/usr/bin/env python3
"""What the phone's CPU samples point at: names for metal19's offsets, from the log of the air-ios run that built the drop.

  gh api repos/OWNER/REPO/actions/jobs/JOB/logs > air-ios.log
  names.py air-ios.log FETCH.txt [PID]

Adds up the "metal19 cpu fn" lines of the fetch (of one process, or of every backboardd) for each of our libraries and
prints the busiest functions: innermost in the library ("self") and anywhere on the stack ("inclusive"), as a share of the
samples taken while the threads ran. Libraries whose names are not in the log keep their offsets.
"""
import base64
import bisect
import collections
import lzma
import re
import sys


def read_names(path):
    names, lib, lines = {}, None, []
    for line in open(path, errors='replace'):
        text = re.sub(r'^\S+Z ', '', line.rstrip('\n'))         # the log's own time stamp
        m = re.match(r'NAMES-BEGIN (\S+)\s+\d+$', text)
        if m:
            lib, lines = re.sub(r'(\.unstripped)?\.dylib$', '', m[1]), []
        elif text == 'NAMES-END' and lib:
            table = [l.split(' ', 1) for l in lzma.decompress(base64.b64decode(''.join(lines))).decode().splitlines()]
            names[lib] = ([int(a, 16) for a, _ in table], [n for _, n in table])
            lib = None
        elif lib:
            lines.append(text)
    return names


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    names, pid = read_names(sys.argv[1]), sys.argv[3] if len(sys.argv) > 3 else r'\d+'
    who, running, found = re.compile(r'MTL2\[%s backboardd' % pid), 0, {}
    for line in open(sys.argv[2], errors='replace'):
        if not who.search(line):
            continue
        m = re.search(r'metal18 cpu .*?, (\d+) samples while running', line)
        if m:
            running += int(m[1])
        m = re.search(r'metal19 cpu fn ab=\S+ (\S+) (self|inclusive) \d+ \(offset:samples\): (.*)', line)
        if m:
            counts = found.setdefault((re.sub(r'\.dylib$', '', m[1]), m[2]), collections.Counter())
            for offset, n in re.findall(r'(0x[0-9a-f]+):(\d+)', m[3]):
                counts[int(offset, 16)] += int(n)
    if not running:
        sys.exit('no samples')
    print(f'{running} samples while running')
    for (lib, kind), counts in sorted(found.items()):
        table = names.get(lib)
        print(f'\n{lib}, {kind}:')
        for offset, n in counts.most_common(25):
            name = f'{offset:#x}'
            if table:
                k = bisect.bisect_right(table[0], offset) - 1
                name = f'{table[1][k]}+{offset - table[0][k]:#x}' if k >= 0 else name
            print(f'  {100 * n / running:5.1f} %  {n:5d}  {name}')


if __name__ == '__main__':
    main()
