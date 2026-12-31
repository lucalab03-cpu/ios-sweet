#!/usr/bin/env python3
"""guestps.py RAM KERNEL_DIR SYMC [NAME|PID...]      What the programs of an iOS in QEMU wait for: their threads' own call stacks.

RAM: the guest's memory (qemu-sweet.py --ram FILE keeps it in a file; or QMP's pmemsave of 0x40000000, 4 GiB). KERNEL_DIR: xnu27.yml's artifact (the
structures' layout comes from its dSYM). SYMC: the shared cache, with csym.py's index beside it. Without a name: the list of the programs.
With --cpu SECONDS in place of a name: which programs used the processors in that time (in per cent of one core).
Nothing runs in the guest for it, so it also shows a program that hangs.
"""
import bisect
import json
import mmap
import os
import re
import struct
import subprocess
import sys
import time

RAM, KERNEL, SYMC = sys.argv[1:4]
WANT = sys.argv[4:]
BASE = 0x40000000
f = open(RAM, 'rb')
ram = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)


def layout():
    """{structure: {field: offset}} out of the dSYM, kept beside it."""
    kept = f'{KERNEL}/layout.json'
    if os.path.exists(kept):
        return json.load(open(kept))
    out = {}
    for s in ('task', 'thread', 'machine_thread', '_vm_map', 'pmap', 'proc', 'proc_forkcopy_data'):
        text = subprocess.run(['llvm-dwarfdump-18', '--name=' + s, '--show-children', '-r', '2', f'{KERNEL}/mach.development.lamu.ctf'], capture_output=True, text=True).stdout
        for m in re.finditer(r'^0x[0-9a-f]+: ( *)DW_TAG_structure_type\n(.*?)(?=^0x[0-9a-f]+: \1(?:DW_TAG|NULL)|\Z)', text, re.S | re.M):
            if 'DW_AT_byte_size' not in m[2] or 'DW_TAG_member' not in m[2]:
                continue
            fields, union = out.setdefault(s, {}), 0
            for x in re.finditer(r'DW_TAG_member\n(.*?)(?=^0x|\Z)', m[2], re.S | re.M):
                name, at = re.search(r'DW_AT_name\s+\("([^"]+)"\)', x[1]), re.search(r'DW_AT_data_member_location\s+\((0x\w+)\)', x[1])
                if name and at:
                    fields.setdefault(name[1], int(at[1], 16) + (union if name[1] == 'p_forkcopy' else 0))      # it sits in a nameless union
                elif at:
                    union = int(at[1], 16) or union
            break
    assert len(out) == 7, 'the layout is not in the dSYM: copy layout.json from an earlier build with the same structures'
    json.dump(out, open(kept, 'w'))
    return out


L = layout()
names = subprocess.run(['llvm-nm-18', '-n', f'{KERNEL}/mach.development.lamu.unstripped'], capture_output=True, text=True).stdout.split('\n')
ksym = {}
klist = []
for line in names:
    p = line.split()
    if len(p) == 3 and p[1] in 'TtSsDdBb':
        ksym[p[2]] = int(p[0], 16)
        klist.append((int(p[0], 16), p[2]))
kaddr = [a for a, _ in klist]


def kname(a):
    i = bisect.bisect_right(kaddr, a) - 1
    return f'{klist[i][1]}+{a - klist[i][0]:#x}' if i >= 0 and a - klist[i][0] < 0x20000 else hex(a)


def phys(pa, n):
    return ram[pa - BASE:pa - BASE + n] if BASE <= pa < BASE + len(ram) else None


def walk(ttep, va, top):
    """16 KiB pages: L1 (index bits 36-46), L2 (25-35), L3 (14-24)"""
    table = ttep
    for shift, mask in ((36, top), (25, 0x7ff), (14, 0x7ff)):
        e = phys(table + (va >> shift & mask) * 8, 8)
        if e is None:
            return None
        e = struct.unpack('<Q', e)[0]
        if not e & 1:
            return None
        pa = e & 0xffffffffc000
        if shift != 14 and not e & 2:
            return (e & 0xffffffffc000 & ~((1 << shift) - 1)) + (va & (1 << shift) - 1)
        table = pa
    return table + (va & 0x3fff)


# where the kernel's own image is: physical = virtual - gVirtBase + gPhysBase, both in the image; the payload's base is found by them
def find_base():
    at = ksym['_gVirtBase']
    for guess in (*range(0x80000000, 0xc0000000, 0x4000), *range(0x140000000, 0x180000000, 0x4000)):   # (the phone's window: the upper 4 GB); the image's 0xfffffff006000000 or 0xfffffff007004000 is somewhere here
        d = phys(guess + (at - 0xfffffff007004000), 8)
        if d and struct.unpack('<Q', d)[0] & 0xffffffff00000000 == 0xfffffff000000000:
            v = struct.unpack('<Q', d)[0]
            p = struct.unpack('<Q', phys(guess + ksym['_gPhysBase'] - 0xfffffff007004000, 8))[0]
            if at - v + p == guess + at - 0xfffffff007004000:
                return v, p
    sys.exit('the kernel is not found in the memory')


vbase, pbase = find_base()
root = struct.unpack('<Q', phys(ksym['_cpu_ttep'] - vbase + pbase, 8))[0]


def kread(va, n):
    out = b''
    while n:
        k = min(n, 0x4000 - (va & 0x3fff))
        pa = walk(root, va, 0x7ff)
        if pa is None:
            return None
        out += phys(pa, k) or bytes(k)
        va, n = va + k, n - k
    return out


def k64(va):
    d = kread(va, 8)
    return struct.unpack('<Q', d)[0] if d else 0


def k32(va):
    d = kread(va, 4)
    return struct.unpack('<I', d)[0] if d else 0


def queue(head, field):
    """queue_enter()'s: the links name the elements, not their links"""
    e, n = k64(head), 0
    while e and e != head and n < 20000:
        yield e
        e, n = k64(e + field), n + 1


class Cache:
    def __init__(self):
        self.header = open(f'{SYMC}/dyld_shared_cache_arm64e', 'rb').read(0x200)
        self.start, self.size = struct.unpack_from('<QQ', self.header, 0xe0)


cache = Cache()
want_symbols = {}


def user(ttep, va, n=8):
    pa = walk(ttep, va & 0x7fffffffff, 0x7ff)
    return phys(pa, n) if pa else None


def stack(ttep, state):
    x = struct.unpack('<33Q', state[8:8 + 33 * 8])
    fp, lr, sp, pc = x[29], x[30], x[31], x[32]
    out, seen = [pc, lr & 0x7fffffffff], 0
    while fp and seen < 60:
        d = user(ttep, fp, 16)
        if d is None:
            break
        nxt, ret = struct.unpack('<QQ', d)
        if not ret:
            break
        out.append(ret & 0x7fffffffff)
        if nxt <= fp:
            break
        fp, seen = nxt, seen + 1
    if len(out) > 2 and out[1] == out[2]:
        del out[1]
    return out


def used(t):
    """recount's per-core tracks of a task: {sync, user, kernel}, 24 bytes each"""
    d = kread(k64(t + L['task']['tk_recount']), 24 * CORES)
    return sum(sum(struct.unpack_from('<QQ', d, 24 * i + 8)) for i in range(CORES)) if d else 0


CORES = k32(ksym['_processor_count'])
tasks = []
for t in queue(ksym['_tasks'], L['task']['tasks']):
    pmap = k64(k64(t + L['task']['map']) + L['_vm_map']['pmap'])
    if not pmap:
        continue
    proc = t - k64(ksym['_proc_struct_size'])
    name = (kread(proc + L['proc']['p_forkcopy'] + L['proc_forkcopy_data']['p_name'], 33) or b'').split(b'\0')[0].decode('latin1')
    tasks.append((k32(proc + L['proc']['p_pid']), name, t, k64(pmap + L['pmap']['ttep']), k64(t + L['task']['all_image_info_addr'])))
if WANT[:1] == ['--cpu']:
    everyone = [(p, n, t) for p, n, t, *_ in tasks]
    before, start = {t: used(t) for _, _, t in everyone}, time.time()
    time.sleep(float(WANT[1]))
    ticks = (time.time() - start) * k64(ksym['_gPEClockFrequencyInfo'] + 72)      # timebase_frequency_hz
    rows = sorted(((100 * (used(t) - before[t]) / ticks, p, n) for p, n, t in everyone), reverse=True)
    print('%d %% in all' % sum(r[0] for r in rows))
    print('\n'.join('%6.1f  %d:%s' % r for r in rows if r[0] >= 1))
    sys.exit()
if not WANT:
    print(' '.join(f'{p}:{n}' for p, n, *_ in tasks))
    sys.exit()

found, addresses = [], set()
for pid, name, t, ttep, info in tasks:
    if name not in WANT and str(pid) not in WANT:
        continue
    d = user(ttep, info + 8 * 23, 8)                            # dyld_all_image_infos.sharedCacheSlide (version 15: after errorTargetDylibPath...)
    threads = []
    for th in queue(t + L['task']['threads'], L['thread']['task_threads']):
        upcb = k64(th + L['thread']['machine'] + L['machine_thread']['upcb'])
        state = kread(upcb, 304) if upcb else None
        cont, event = k64(th + L['thread']['continuation']), k64(th + L['thread']['wait_event'])
        threads.append((k64(th + L['thread']['thread_id']), k32(th + L['thread']['state']), cont, event, stack(ttep, state) if state else []))
    found.append((pid, name, ttep, info, threads))

for pid, name, ttep, info, threads in found:
    # what is loaded from files of its own, not from the shared cache: dyld_all_image_infos' infoArrayCount and infoArray
    d = user(ttep, info, 16)
    count, array = (struct.unpack('<Q', d[:8])[0] >> 32, struct.unpack('<Q', d[8:])[0]) if d else (0, 0)
    own = {}
    for i in range(min(count, 5000)):
        d = user(ttep, array + 24 * i, 16)
        if not d:
            continue
        base, path = struct.unpack('<QQ', d)
        text = b''
        while len(text) < 1024 and b'\0' not in text:
            c = user(ttep, path + len(text), 1)
            if not c:
                break
            text += c
        text = text.split(b'\0')[0].decode('latin1')
        if not text.startswith(('/System/Library/Frameworks', '/System/Library/PrivateFrameworks', '/usr/lib/')) or (count < 40):
            own[base] = text
    # the cache's slide: the first address of a stack that is libsystem_kernel's syscall is not known, so read it from dyld's structure
    slide = None
    d = user(ttep, info, 320)
    if d:
        w = struct.unpack('<40Q', d)
        slide = next((x for x in w[15:30] if 0 < x < 1 << 32 and not x & 0x3fff and x > 0x4000), 0)
    print(f'\n== {name} [{pid}]  cache slide {slide:#x}' if slide is not None else f'\n== {name} [{pid}]')
    print(''.join(f'   {b:#x} {n}\n' for b, n in sorted(own.items())), end='')
    inside = lambda a: slide is not None and cache.start <= a - slide < cache.start + cache.size  # noqa: E731
    ask = sorted({a - slide for *_, s in threads for a in s if inside(a)})
    known = {}
    for i in range(0, len(ask), 400):
        text = subprocess.run([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'csym.py'), SYMC, 'at'] + [hex(a) for a in ask[i:i + 400]], capture_output=True, text=True).stdout
        for line in text.strip().split('\n'):
            a, rest = line.split(' ', 1)
            known[int(a, 16)] = rest
    for tid, state, cont, event, s in threads:
        print(f'-- thread {tid}, state {state:#x}, {"waits in " + kname(cont) if cont else "waits inside the kernel" if event else "runs"}, event {kname(event)}')
        for a in s:
            print('    ' + (known.get(a - slide, hex(a - slide)) if inside(a) else hex(a)))
