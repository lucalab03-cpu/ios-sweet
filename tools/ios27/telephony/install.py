#!/usr/bin/env python3
"""install.py ROOT PROGRAM [--without LABEL]...    telephonyd (build-mac.sh's) into a root of iOS 27, or into a package's tree that holds the root's launchd.plist.

The job starts it on demand, by the first lookup of one of its two services. --without takes jobs of ours out of the list (sweet.mtl27test, sweet.mmcheck)."""
import argparse
import os
import plistlib
import shutil

ap = argparse.ArgumentParser(description=__doc__)
ap.add_argument('root')
ap.add_argument('program')
ap.add_argument('--without', action='append', default=[])
a = ap.parse_args()

there = '/usr/local/bin/telephonyd'
os.makedirs(os.path.dirname(a.root + there), exist_ok=True)
shutil.copyfile(a.program, a.root + there)
os.chmod(a.root + there, 0o755)

name = a.root + '/System/Library/xpc/launchd.plist'
with open(name, 'rb') as f:
    d = plistlib.load(f)
jobs = d['LaunchDaemons']
for label in a.without:
    assert label.startswith('sweet.'), label
    del jobs[f'/System/Library/LaunchDaemons/{label}.plist']
services = ['com.apple.commcenter.xpc', 'com.apple.commcenter.coretelephony.xpc']
for path, job in jobs.items():
    assert path.endswith('/sweet.telephonyd.plist') or not set(services) & set(job.get('MachServices', {})), path
log = '/private/var/tmp/sweet-telephonyd.log'
jobs['/System/Library/LaunchDaemons/sweet.telephonyd.plist'] = {
    'Label': 'sweet.telephonyd', 'ProgramArguments': [there], 'MachServices': dict.fromkeys(services, True), 'UserName': 'mobile',
    'StandardOutPath': log, 'StandardErrorPath': log}
with open(name, 'wb') as f:
    plistlib.dump(d, f, fmt=plistlib.FMT_BINARY)
print(f'install: telephonyd, its job, without {a.without}')
