#!/usr/bin/env python3
"""A kernel with new patches, without a Mac (2026-12-23: GitHub's free Macs were not to be had for hours).

  build.py BASE_KERNEL_DIR XNU_TREE_ROOT BASE_LOG PATCH_DIR BASE_LAST_PATCH CLANG_BIN LD LIBDISPATCH OUT [EXTRA_FILE...]

A finished xnu.yml run leaves everything a relink needs: its artifact xnu-kernel holds kernel.development.sweet.link (all the
object files, in link order, and the link's arguments) and xnu-buildtree the patched source with the generated headers. Here
the patches after BASE_LAST_PATCH are applied to that source, the .c/.cpp files they change are compiled with the very command
lines of the Mac's log, and the kernel is linked again with ld64.

Checked on the way: each of those files is first compiled UNCHANGED and compared with the Mac's object, section by section.
A patch that changes a header also needs the files that use what changed: name them as EXTRA_FILE (path in the source tree);
the script lists the changed headers and stops if none of them is said to be fine with "headers-ok".
"""
import datetime, glob, hashlib, os, re, shlex, struct, subprocess, sys

ROOT = '/Users/runner/work/ios-sweet/ios-sweet/dxb'     # the Mac's paths: the command lines and __FILE__ stay as they were
OBJ = ROOT + '/build/xnu.obj/DEVELOPMENT_ARM64_SWEET'
XCODE = '/Applications/Xcode_16.app/Contents/Developer/Toolchains/XcodeDefault.xctoolchain/usr/bin/'


def sections(path):
    d = open(path, 'rb').read()
    out, o = {}, 32
    for _ in range(struct.unpack_from('<I', d, 16)[0]):
        cmd, size = struct.unpack_from('<II', d, o)
        if cmd == 0x19:
            for k in range(struct.unpack_from('<I', d, o + 64)[0]):
                q = o + 72 + 80 * k
                name = '%s,%s' % tuple(d[a:a + 16].rstrip(b'\0').decode() for a in (q + 16, q))
                _, length, offset = struct.unpack_from('<QQI', d, q + 32)
                zero = struct.unpack_from('<I', d, q + 64)[0] & 0xff in (1, 12)
                out[name] = (length, b'' if zero else d[offset:offset + length])
        o += size
    return out


def symbols(path):
    d = open(path, 'rb').read()
    o = 32
    for _ in range(struct.unpack_from('<I', d, 16)[0]):
        cmd, size = struct.unpack_from('<II', d, o)
        if cmd == 2:
            at, n, strings, _ = struct.unpack_from('<4I', d, o + 8)
            starts = (strings + struct.unpack_from('<I', d, at + 16 * k)[0] for k in range(n))
            return set(d[a:d.index(b'\0', a)].decode() for a in starts)
        o += size


def compare(mine, macs):
    a, b = sections(mine), sections(macs)
    same = True
    for name in sorted(set(a) | set(b)):
        if name.startswith('__DWARF') or name in ('__LD,__compact_unwind',):
            continue
        x, y = a.get(name, (0, b'')), b.get(name, (0, b''))
        if x == y:
            continue
        same = False
        if name.endswith('__text') and x[0] == y[0]:
            n = sum(x[1][i:i + 4] != y[1][i:i + 4] for i in range(0, x[0], 4))
            print('    %s: %d of %d instructions differ' % (name, n, x[0] // 4))
        else:
            print('    %s: %d bytes here, %d on the Mac%s' % (name, x[0], y[0], '' if x[0] != y[0] else ', other contents'))
    return same


def unpack(archive, to):
    d = open(archive, 'rb').read()
    assert d[:8] == b'!<arch>\n'
    o, files = 8, []
    while o < len(d):
        name, size = d[o:o + 16].decode().strip(), int(d[o + 48:o + 58])
        body = d[o + 60:o + 60 + size]
        o += 60 + size + (size & 1)
        if name.startswith('#1/'):
            n = int(name[3:])
            name, body = body[:n].rstrip(b'\0').decode(), body[n:]
        if name.startswith('__.SYMDEF'):
            continue
        path = '%s/%04d_%s' % (to, len(files), os.path.basename(name))
        open(path, 'wb').write(body)
        files.append(path)
    return files


def commands(log):
    out = {}
    for line in open(log, errors='replace'):
        line = re.sub(r'^\S+Z ', '', line.rstrip('\n')).rstrip()
        if line.startswith(XCODE) and ' -c ' in line:
            words = shlex.split(line)
            if words[-1].startswith((ROOT, './')):
                out[words[-1].replace(ROOT + '/xnu/', '').replace(ROOT + '/', '')] = words
    return out


def compile_one(words, source, to, clang, where):
    args, skip = [], False
    for i, w in enumerate(words[1:-1], 1):
        if skip:
            skip = False
        elif w in ('-arch', '-MF', '-o'):
            skip = True
        elif w.startswith('-mmacosx-version-min') or w in ('-MD', '-MP', '-c'):
            pass
        else:
            args.append(w)
    tool = clang + ('/clang++' if words[0].endswith('++') else '/clang')
    cmd = [tool, '-target', 'arm64-apple-macos15.0', '-Wno-everything', '-Wno-error'] + args + ['-Wno-everything', '-c', source, '-o', to]
    r = subprocess.run(cmd, cwd=where, capture_output=True, text=True)
    if r.returncode:
        print(r.stderr[-6000:])
        sys.exit('::error::%s does not compile' % source)


def main():
    base, tree, log, patches, last, clang, ld, libdispatch, out = sys.argv[1:10]
    extra = sys.argv[10:]
    assert os.path.realpath(tree) == os.path.realpath(ROOT)
    os.makedirs(out, exist_ok=True)
    work = out + '/work'
    os.makedirs(work, exist_ok=True)
    link = base + '/kernel.development.sweet.link/kernel.development.sweet'
    os.makedirs(work + '/o', exist_ok=True)
    objects = unpack(link + '.a', work + '/o')
    print(len(objects), 'object files of the Mac build')
    cmds = commands(log)
    print(len(cmds), 'command lines in its log')
    xnu = ROOT + '/xnu'

    new = [p for p in sorted(glob.glob(patches + '/*.patch')) if os.path.basename(p)[:4].isdigit() and os.path.basename(p)[:4] > last]
    changed = []
    for p in new:
        changed += re.findall(r'^\+\+\+ b/(\S+)', open(p).read(), re.M)
        print('patch:', os.path.basename(p))
    changed = sorted(set(changed))
    headers = [f for f in changed if f.endswith(('.h', '.defs', '.s'))]
    if headers and 'headers-ok' not in extra:
        sys.exit('::error::headers changed (%s): name the files that need them, and "headers-ok"' % ', '.join(headers))
    print('headers changed, taken as said to matter only to the files compiled here:', ', '.join(headers) or 'none')
    sources = [f for f in changed if f.endswith(('.c', '.cpp'))] + [f for f in extra if f != 'headers-ok']

    def object_of(source):
        name = os.path.basename(source)
        name = re.sub(r'\.cpp$', '.cpo', re.sub(r'\.c$', '.o', name))
        mine = [o for o in objects if os.path.basename(o)[5:] == name]
        if len(mine) != 1:
            sys.exit('::error::%s: %d objects of that name' % (name, len(mine)))
        return mine[0]

    def where(source):
        return '%s/%s/DEVELOPMENT' % (OBJ, source.split('/')[0])

    print('--- the same files unchanged, against the Mac\'s objects')
    for s in sources:
        t = work + '/' + os.path.basename(s) + '.base.o'
        compile_one(cmds[s], xnu + '/' + s, t, clang, where(s))
        print('  ', s)
        if compare(t, object_of(s)):
            print('    identical')

    print('--- the patches')
    for p in new:
        subprocess.run(['git', 'apply', '--unsafe-paths', '--directory=' + xnu, os.path.abspath(p)], check=True, cwd='/')
    for s in sources:
        o = object_of(s)
        was = set(sections(o))
        compile_one(cmds[s], xnu + '/' + s, o, clang, where(s))
        lost = [n for n in was - set(sections(o)) if not n.startswith('__DWARF')]
        print('  ', s, 'compiled', '(sections gone: %s)' % lost if lost else '')

    # the version string: this build's date
    v = OBJ + '/version.c'
    text = open(v).read()
    now = datetime.datetime.now(datetime.timezone.utc).strftime('%a %b %d %H:%M:%S UTC %Y')
    text, n = re.subn(r'(Darwin Kernel Version [0-9.]+: )[^;]*;', r'\g<1>%s;' % now, text)
    print('version string dated', now, '(%d place(s))' % n)
    open(work + '/version.c', 'w').write(text)
    vs = [k for k in cmds if k.endswith('/version.c')][0]
    compile_one(cmds[vs], work + '/version.c', object_of('version.c'), clang, OBJ)

    # what the Mac takes from elsewhere
    more = []
    compile_one(cmds['libsa/nonlto.c'], xnu + '/libsa/nonlto.c', work + '/nonlto.o', clang, OBJ)
    more.append(work + '/nonlto.o')
    here = os.path.dirname(os.path.abspath(__file__))
    for s in ('chkstk.s', 'profile.c'):
        o = work + '/' + s + '.o'
        subprocess.run([clang + '/clang', '-target', 'arm64-apple-macos15.0', '-mkernel', '-O2', '-c', here + '/' + s, '-o', o], check=True)
        more.append(o)
    inc = [w for w in cmds['libsa/nonlto.c'] if w.startswith('-I') and w != '-I.']
    o = work + '/firehose_buffer.o'
    cmd = [clang + '/clang', '-target', 'arm64-apple-macos15.0', '-Wno-everything', '-nostdinc', '-Os', '-fno-builtin', '-mkernel', '-g',
           '-std=gnu11', '-fblocks', '-DKERNEL=1', '-DKERNEL_PRIVATE', '-DPRIVATE', '-DDISPATCH_USE_DTRACE=0',
           '-DOS_ATOMIC_CONFIG_MEMORY_ORDER_DEPENDENCY=1', '-DOS_ATOMIC_CONFIG_STARVATION_FREE_ONLY=1',
           '-I' + libdispatch + '/src', '-I' + libdispatch + '/src/firehose', '-I' + libdispatch, '-I' + libdispatch + '/private'] + inc + \
          ['-c', libdispatch + '/src/firehose/firehose_buffer.c', '-o', o]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        print(r.stderr[:8000])
        sys.exit('::error::firehose_buffer.c does not compile')
    print('firehose_buffer.o:', {k: s[0] for k, s in sections(o).items() if not k.startswith('__DWARF')})
    more.append(o)

    # the link, with the Mac's arguments
    args = []
    for w in open(link + '.linkarguments').read().replace('"', '').split():
        if w.startswith('-Wl,'):
            args += w[4:].split(',')
        elif w.startswith('-mmacosx-version-min='):
            args += ['-platform_version', 'macos', w.split('=')[1], w.split('=')[1]]
        elif w in ('-arch', 'arm64'):
            args.append(w)
        elif w not in ('-nostdlib', '-fapple-kext') and not w.startswith(('-L', '-l', '-D')):
            sys.exit('::error::unknown link argument ' + w)
    args = [w for w in args if w != '-new_linker']
    k = [k for k in range(len(args)) if args[k:k + 3] == ['-rename_segment', '__LASTDATA_CONST', '__LAST']]
    del args[k[0]:k[0] + 3]         # in the file for those who link kexts into the kernel, not in the kernel's own link
    open(work + '/list', 'w').write('\n'.join(objects) + '\n')
    kernel = out + '/kernel.development.sweet'
    subprocess.run([ld, '-S'] + args + ['-alias_list', link + '.alias.exp', '-sectcreate', '__LINKINFO', '__symbolsets',
                    OBJ + '/symbolsets.plist', '-segprot', '__LINKINFO', 'r--', 'r--', '-filelist', work + '/list'] + more + ['-o', kernel], check=True)

    print('--- the kernel against the Mac\'s, sections')
    a, b = sections(kernel), sections(base + '/kernel.development.sweet')
    for n in sorted(set(a) | set(b)):
        x, y = a.get(n, (None,))[0], b.get(n, (None,))[0]
        if x != y:
            print('  %-32s %s here, %s on the Mac' % (n, x, y))
    names = [symbols(k) for k in (kernel, base + '/kernel.development.sweet')]
    print('names only here:', ' '.join(sorted(names[0] - names[1])[:60]))
    print('names only on the Mac:', ' '.join(sorted(names[1] - names[0])[:80]))
    print(hashlib.sha256(open(kernel, 'rb').read()).hexdigest(), os.path.getsize(kernel), kernel)


main()
