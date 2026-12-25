#!/usr/bin/env python3
"""tune.py ROOT: the Moto G05's own settings in iOS 27's files (called by tune.sh).

  - Italian first, English behind it; Italy's region and time zone
  - no data migration: nothing to bring over, the apps it would install are staged, and it takes minutes before the first picture
  - surfaces of 32 bits a pixel. HasExtendedColorDisplay is the iPhone 11's own answer, and CoreAnimation then gives the window server
    'w40a' surfaces: 64 bits a pixel, twice the memory traffic of each frame on this GPU, for colours the G05's panel does not have.
    CAEnableDeepFramebuffer is Apple's switch for it (as on iOS 16, tools/sweetgl)
  - the media library's directory
  - more memory for every program with a limit: the Metal driver compiles shaders and keeps its buffers inside the program that draws (Apple's
    does it in a service and in the kernel), and this phone has 8 GB, the iPhone 11 4. With Apple's 15 MB iconservicesagent, which draws the
    icons, was ended each time it had nothing left to do (JETSAM_REASON_MEMORY_PERPROCESSLIMIT)
  - until the GPU has its Metal driver: CoreAnimation draws with the CPU. Its asynchronous layers end backboardd there
    (CA_DISABLE_ASYNCHRONOUS) and it has no Liquid Glass (the feature flag Solarium off): scion-kernel's 84-ca-software.sh
"""
import os
import plistlib
import sys

ROOT = sys.argv[1]
SOFTWARE = os.environ.get('CA_SOFTWARE', '1') == '1'
MORE_MEMORY = 128       # MB, on top of each of Apple's limits


def edit(path, change, owner=(0, 0), mode=0o644):
    path = ROOT + path
    try:
        with open(path, 'rb') as f:
            data = plistlib.load(f)
    except FileNotFoundError:
        data = {}
    change(data)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as f:
        plistlib.dump(data, f, fmt=plistlib.FMT_BINARY)
    os.chown(path, *owner)
    os.chmod(path, mode)


def main():
    edit('/private/var/mobile/Library/Preferences/.GlobalPreferences.plist', lambda d: d.update(
        AppleLanguages=['it-IT', 'en-IT'], AppleLocale='it_IT', AppleLanguagesDidMigrate='24A446',
        CAEnableDeepFramebuffer=False), (501, 501), 0o600)

    # backboardd compares the build with the last one that ran here; launchd's own list keeps the migrator from starting
    build = plistlib.load(open(ROOT + '/System/Library/CoreServices/SystemVersion.plist', 'rb'))['ProductBuildVersion']
    edit('/private/var/mobile/Library/Preferences/com.apple.migration.plist', lambda d: d.update(LastSystemVersion=build), (501, 501), 0o600)
    edit('/private/var/db/com.apple.xpc.launchd/disabled.plist', lambda d: d.update({'com.apple.datamigrator': True}))

    def job(d):
        jobs = [j for k, j in d['LaunchDaemons'].items() if j.get('Label') == 'com.apple.backboardd']
        assert len(jobs) == 1
        env = jobs[0].setdefault('EnvironmentVariables', {})
        env.pop('CA_DISABLE_ASYNCHRONOUS', None)
        if SOFTWARE:
            env['CA_DISABLE_ASYNCHRONOUS'] = '1'
    edit('/System/Library/xpc/launchd.plist', job)

    def flag(d):
        d.pop('Solarium', None)
        if SOFTWARE:
            d['Solarium'] = {'Enabled': False}
    edit('/private/var/preferences/FeatureFlags/Domain/SwiftUI.plist', flag)

    def limits(d):
        """Apple's values are kept beside the new ones, so a second run does not add twice."""
        apple = d.setdefault('SweetAppleLimits', {})

        def walk(x, path):
            for k, v in list(x.items()):
                if isinstance(v, dict) and k != 'SweetAppleLimits':
                    walk(v, path + '/' + k)
                elif k.endswith('MemoryLimit') and isinstance(v, int):
                    v = apple.setdefault(path + '/' + k, v)
                    x[k] = v + MORE_MEMORY if v > 0 else v
        walk(d, '')
    edit('/System/Library/LaunchDaemons/com.apple.jetsamproperties.N104.plist', limits)

    # the media library's directory, which a restore makes: without it Settings and atc end in MusicLibrary (scion-kernel's 45-media-library.sh)
    for d in ('', '/iTunes', '/Music'):
        d = ROOT + '/private/var/mobile/Media/iTunes_Control' + d
        os.makedirs(d, exist_ok=True)
        os.chown(d, 501, 501)

    zone = ROOT + '/private/var/db/timezone/localtime'
    os.makedirs(os.path.dirname(zone), exist_ok=True)
    if os.path.lexists(zone):
        os.unlink(zone)
    os.symlink('/var/db/timezone/zoneinfo/Europe/Rome', zone)
    print('tune: Italian, Europe/Rome, CoreAnimation', 'by the CPU, no Liquid Glass' if SOFTWARE else 'by the GPU')


if __name__ == '__main__':
    main()
