#!/usr/bin/env python3
"""logarchive.py CARD OUT [N]: iOS's own log (logd's store) out of a card's image, also while QEMU runs on it, as a .logarchive: the last N files (3) of Persist and
Special, timesync, uuidtext. To read it on Linux: github.com/mandiant/macos-UnifiedLogs (Apache-2.0), examples/unifiedlog_iterator:
    unifiedlog_iterator --mode log-archive --input OUT --output OUT.csv --format csv
The programs write their lines only with the boot-arg sweetoslog=1; a subsystem's debug lines need its plist in /System/Library/Preferences/Logging/Subsystems
(DEFAULT-OPTIONS: Level: Enable Debug, Persist Debug). What comes out is the phone's: not for git."""
import sys,os
card,out=sys.argv[1:3]; n=int(sys.argv[3]) if len(sys.argv)>3 else 3
keep=n
src=open(os.path.join(os.path.dirname(os.path.abspath(__file__)),'hfsget.py')).read(); src=src[:src.index("if want.endswith('*')")]
sys.argv=['hfsget.py',card,'/']; exec(src)
D='/private/var/db/diagnostics/'; U='/private/var/db/uuidtext/'
def put(p,o):
    os.makedirs(os.path.dirname(o),exist_ok=True); b=content(where[p]); open(o,'wb').write(b); return len(b)
for k in ('Persist','Special','timesync'):
    f=sorted(p for p in where if p.startswith(D+k+'/') and where[p] in files and not p.endswith('.migrated'))
    for p in (f if k=='timesync' else f[-keep:]): put(p,out+'/'+p[len(D):])
m=0
for p in where:
    if p.startswith(U) and where[p] in files and not os.path.exists(out+'/'+p[len(U):]): put(p,out+'/'+p[len(U):]); m+=1
print(m,'uuidtext new')
