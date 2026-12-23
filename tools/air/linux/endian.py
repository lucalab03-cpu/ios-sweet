"""Mesa's u_endian.h asks the compiler for the byte order (air-ios.yml has the same edit). endian.py MESA"""
import pathlib
import re
import sys

p = pathlib.Path(sys.argv[1]) / "src/util/u_endian.h"
s = p.read_text()
err = re.compile(r'^[ \t]*#[ \t]*error[ \t]+"UTIL_ARCH_LITTLE_ENDIAN and/or UTIL_ARCH_BIG_ENDIAN were unset\."[ \t]*$', re.M)
fallback = "\n".join([
    "#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__",
    "#undef UTIL_ARCH_LITTLE_ENDIAN",
    "#undef UTIL_ARCH_BIG_ENDIAN",
    "#define UTIL_ARCH_LITTLE_ENDIAN 1",
    "#define UTIL_ARCH_BIG_ENDIAN 0",
    "#else",
    '#error "UTIL_ARCH_LITTLE_ENDIAN and/or UTIL_ARCH_BIG_ENDIAN were unset."',
    "#endif",
])
s, n = err.subn(lambda m: fallback, s)
if n != 1:
    raise SystemExit("u_endian.h: #error line not found (%d)" % n)
p.write_text(s)
