#!/usr/bin/env python3
"""qsample.py: where the programs of iOS 27 spend their time, whole call chains and not only the last function, on a run in QEMU.

  qsample.py take MONITOR SLIDE SECONDS OUT [EVERY_MS]   stops the guest every so often (30 ms) through QEMU's gdb stub and writes the user stack of every processor, with
                                                         the program's page table (TTBR0_EL1); MONITOR: QEMU's QMP socket, SLIDE: the shared cache's ("SWEET PROF ... slide")
  qsample.py show SYMC STACKS [TTBR] [N]                 the programs, or one's functions: the share of the samples they are in, then the last ones; SYMC as csym.py's
  qsample.py who SYMC STACKS TTBR REGEX [DEPTH] [N]      who calls the functions that match

It is how the class search that went through 306 names was found (cache-words-lamu.txt, namedClassTableHash; 31/12/2026)."""
import collections
import json
import os
import re
import socket
import sys
import time

USER = 0x7fffffffff


class Gdb:
    def __init__(self, monitor, port=1234):
        q = socket.socket(socket.AF_UNIX)
        q.connect(monitor)
        self.q = q.makefile('rwb')
        self.q.readline()
        self.qmp('qmp_capabilities')
        self.qmp('human-monitor-command', **{'command-line': 'gdbserver tcp::%d' % port})
        self.s = socket.create_connection(('127.0.0.1', port))
        self.s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.buf = b''
        self.cmd('?')
        self.cmd('qSupported:xmlRegisters=aarch64')
        found = [re.search(r'<reg [^>]*name="TTBR0_EL1"[^>]*regnum="(\d+)"', self.xml(n)) for n in re.findall(r'href="([^"]+)"', self.xml('target.xml'))]
        self.ttbr0 = next(int(m[1]) for m in found if m)
        self.threads, r = [], self.cmd('qfThreadInfo')
        while r and r[0] == 'm':
            self.threads += r[1:].split(',')
            r = self.cmd('qsThreadInfo')

    def qmp(self, command, **arguments):
        self.q.write(json.dumps({'execute': command, 'arguments': arguments}).encode() + b'\n')
        self.q.flush()
        while True:
            r = json.loads(self.q.readline())
            if 'return' in r or 'error' in r:
                return r

    def send(self, p):
        self.s.sendall(b'$' + p.encode() + b'#%02x' % (sum(p.encode()) & 255))

    def receive(self, t=5.0):
        end = time.time() + t
        while True:
            i = self.buf.find(b'$')
            j = self.buf.find(b'#', i) if i >= 0 else -1
            if j >= 0 and len(self.buf) >= j + 3:
                p, self.buf = self.buf[i + 1:j], self.buf[j + 3:]
                self.s.sendall(b'+')
                return p.decode('latin1')
            self.s.settimeout(max(0.05, end - time.time()))
            try:
                d = self.s.recv(65536)
            except TimeoutError:
                return None
            if not d:
                return None
            self.buf += d

    def cmd(self, p):
        self.send(p)
        return self.receive()

    def xml(self, name):
        text = ''
        while True:
            r = self.cmd('qXfer:features:read:%s:%x,ffb' % (name, len(text)))
            if not r or r[0] == 'E':
                return text
            text += r[1:]
            if r[0] == 'l':
                return text

    def reg(self, n):
        v = self.cmd('p%x' % n)
        return int.from_bytes(bytes.fromhex(v[:16]), 'little') if v and len(v) >= 16 else 0

    def close(self):
        self.send('D')
        self.receive(3)
        self.qmp('human-monitor-command', **{'command-line': 'gdbserver none'})
        self.qmp('cont')


def take(monitor, slide, seconds, out, every='30'):
    slide, n, g, t0 = int(slide, 16), 0, Gdb(monitor), time.time()
    with open(out, 'w') as o:
        while time.time() - t0 < float(seconds):
            g.send('c')
            time.sleep(float(every) / 1000)
            g.s.sendall(b'\x03')
            g.receive()
            for k in g.threads:
                g.cmd('Hg' + k)
                pc = g.reg(32)
                if pc >> 40:            # in the kernel
                    continue
                stack, fp = [pc & USER, g.reg(30) & USER], g.reg(29) & USER
                for _ in range(60):
                    m = g.cmd('m%x,10' % fp)
                    if not m or len(m) < 32:
                        break
                    b = bytes.fromhex(m)
                    fp, lr = int.from_bytes(b[:8], 'little') & USER, int.from_bytes(b[8:], 'little') & USER
                    if not lr:
                        break
                    stack.append(lr)
                    if not fp:
                        break
                o.write('%x %s\n' % (g.reg(g.ttbr0), ' '.join('%x' % (a - slide if a - slide >= 0x180000000 else a) for a in stack)))
                n += 1
    g.close()
    print(n, 'stacks')


def names(symc):
    sys.argv = ['csym.py', symc]
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import csym
    memo = {}

    def name(a):
        v = int(a, 16)
        if v not in memo:
            memo[v] = 'the program itself' if v < 0x180000000 else ' '.join(csym.lookup(v)[:2])
        return memo[v]
    return name


def chain(row, name):
    """the second place is the link register: the caller only while the last function has made no frame"""
    s = [name(a) for a in row]
    return s if len(s) < 3 or s[1] not in s[2:3] + s[:1] and re.search(r'VARIANT|_mach_|mapStr|strcmp|memcmp', s[0]) else s[:1] + s[2:]


def show(symc, stacks, ttbr='', n='40'):
    name, rows = names(symc), collections.defaultdict(list)
    for line in open(stacks):
        t, *row = line.split()
        rows[t].append(row)
    for t, rs in sorted(rows.items(), key=lambda x: -len(x[1]))[:None if ttbr else 12]:
        if ttbr and t != ttbr:
            continue
        inside, last, image = collections.Counter(), collections.Counter(), collections.Counter()
        for r in rs:
            s = chain(r, name)
            last[s[0]] += 1
            inside.update(set(s))
            image.update({x.split(' ')[0] for x in s})
        print(t, len(rs), 'samples:', ', '.join('%s %d' % x for x in image.most_common(12)))
        for title, c in (('in', inside), ('last', last)) if ttbr else ():
            print(title)
            for k, v in c.most_common(int(n)):
                print('%5.1f %% %s' % (100 * v / len(rs), k[:150]))


def who(symc, stacks, ttbr, regex, depth='6', n='15'):
    name, c, total = names(symc), collections.Counter(), 0
    for line in open(stacks):
        t, *row = line.split()
        if t != ttbr:
            continue
        total += 1
        s = chain(row, name)
        i = next((i for i, x in enumerate(s) if re.search(regex, x)), None)
        if i is not None:
            c[' < '.join(x[:80] for x in s[i:i + int(depth)])] += 1
    print(sum(c.values()), 'of', total)
    for k, v in c.most_common(int(n)):
        print('%5.1f %% %s' % (100 * v / total, k))


if __name__ == '__main__':
    if len(sys.argv) < 4 or sys.argv[1] not in ('take', 'show', 'who'):
        sys.exit(__doc__)
    {'take': take, 'show': show, 'who': who}[sys.argv[1]](*sys.argv[2:])
