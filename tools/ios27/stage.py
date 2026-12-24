#!/usr/bin/env python3
"""The files of iOS 27 for the Moto G05, out of Apple's three images, into a directory (as root, on Linux).

  stage.py OS_ROOT SYSTEMOS_ROOT APPOS_ROOT OUT      the three images mounted with apfs-fuse (their "root")

After scion-kernel's stage-full-root.sh (which files go where) and ElfariaKensington/a21s-ios27's list of what a phone of this kind does
without. Left out: other languages than English and Italian, voices, models for a neural engine this phone does not have, the watch, films,
apps that need hardware or an account that are not here. The shared cache is not copied: mkhfs.py puts the rewritten one in. Owners and modes
are kept, hard links too. Everything written here is Apple's: it stays on the computer that made it.
"""
import errno
import os
import plistlib
import re
import shutil
import stat
import sys
from concurrent.futures import ThreadPoolExecutor

LANGUAGES = ('en', 'it', 'en_GB', 'en_US', 'en_AU', 'Base', 'English', 'Italian')
OUT_DIRS = '''
/usr/standalone /usr/share/i18n /usr/share/tokenizer /usr/share/morphun /usr/libexec/Moments.framework /.resolve /.nofollow /.b
/Library/Audio/Tunings /System/Library/Audio/Tunings /System/Library/NanoTimeKit /System/Library/NanoPreferenceBundles
/System/Library/Health /System/Library/Assistant /System/Library/Photos /System/Library/VideoProcessors /System/Library/Isp
/System/Library/Pearl /System/Library/ImagingNetworks /System/Library/ProductDocuments /System/Library/ScreenReader
/System/Library/DriverExtensions /System/Library/FlowTools /System/Library/CoreServices/RawCameraSupport.bundle
/System/Library/CoreServices/RawCamera.bundle /System/Library/CoreServices/RawCameraBundles /System/Library/AppPlaceholders
/System/Library/CoreServices/BluetoothUIService.app /System/Library/CoreServices/ClarityBoard.app /System/Library/CoreServices/CarPlay.app
/System/Library/CoreServices/VoiceOverTouch.app /System/Library/CoreServices/GameOverlayUI.app
/System/Library/Fonts/CoreAddition /System/Library/GeoServicesData'''.split()
OUT_NAMES = re.compile(r'''(\.mlmodelc|\.weights|\.hwx|\.mov|\.nlembedding|weight\.bin|\.reality|\.ktx|\.scnz|\.usdz|\.caar|\.mps|\.rtlib|\.symbols
	|\.espresso\.[a-z]+)$'''.replace('\n', '').replace('\t', ''))
OUT_ASSETS = re.compile('/PreinstalledAssetsV2/.*(VoiceServices|SharingDeviceAssets|TTSAX|SiriVoice|Trial_Siri|MacinTalk)')
LINGUISTIC = re.compile('/System/Library/LinguisticData/RequiredAssets_(?!en|it|root)')
# only their Info.plist stays (a21s-ios27's list: nothing on the way to the home screen reads the rest)
EMPTY_FRAMEWORKS = set('''
CoreEmoji MediaAnalysis VoiceServices GPUCompiler CVNLP iWorkImport NanoUniverse TextToSpeechMauiSupport GESS TextRecognition VisionCore SiriSetup
CoreSceneUnderstanding AvatarKit SpotlightResources CoreHandwriting CoreRE CameraEffectsKit VisualLookUp SiriTTSService HomeUI HeadphoneSettingsUI
HeadphoneConfigs HeadphoneAssets IntelligenceFlowPlannerSupport Moments PassKitUI WorkoutUI Morpheus AppleCVA AppleCV3D SceneIntelligence
ImagePlaygroundInternal AltruisticBodyPoseKit Vision MetalPerformanceShaders MetalPerformancePrimitives PHASE CreateML CreateMLComponents
MusicUnderstanding SoundAnalysis HealthKit TranslationDaemon SiriMessagesUI HomeUICommon MentalHealthUI SILManager DocumentUnderstanding PhotoAnalysis
VoiceTriggerUI CoreBluetoothUI CoreMLOdie CarPlayUIServices CarPlaySetup PersonalizationPortraitInternals SpeakerRecognition JournalUI
IntelligencePlatformCore CoreIDVUI GameStoreKit CoreSuggestionsInternals CoreThreadRadio AssistantServices FitnessUI HeartRhythmUI CorePhotogrammetry
MCCKitCategorization PromotedContentPrediction DigitalTouchShared FinanceKit ImagePlayground MetalFX ClassKit AdAttributionKit
WirelessInsights SiriInference ResponseKit BridgePreferences SeymourServices EmbeddingCore TextToSpeech ScreenTimeSettingsUI'''.split())
OUT_APPS = set('''
Setup HeadphoneProxService DiagnosticsService Diagnostics SOSBuddy ContinuityCaptureShieldUI HDSViewService GameCenterWidgets MomentsUIService
SupportFlow FTMInternal ShazamEventsApp CompanionSetup CarPlaySettings KaleidoscopePosterApp ClarityCamera ClarityPhotos CheckerBoard Climate
Vehicle TirePressure Trip Media Closures CheckerBoardRemoteSetup FMDMagSafeSetupRemoteUI SafetyMonitorApp Campo Jellyfish HearingApp RecoverDeviceUI
Games GameTrampoline WritingToolsUIService'''.split()) | {'Enhanced Logging', 'Device Recovery Assistant', 'Feedback Assistant iOS', 'Text Message Filter'}
STAGED_APPS = set('''
MobileNotes Weather MobileMail Reminders MobilePhone InCallService VoiceMemos Shortcuts MobileCal Measure Stocks Camera MobileSafari Calculator Photos
MobileTimer FaceTime Tips Files Compass Contacts MobileSMS Maps Preview Magnifier MessagesViewService Passwords'''.split())
FRAMEWORK = re.compile(r'/System/Library/(?:Private)?Frameworks/([^/]+)\.framework/([^/]+)')
CACHE = '/System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e'


def wanted(path, is_dir):
    name = path.rsplit('/', 1)[1]
    if name.endswith('.lproj') and name[:-6] not in LANGUAGES or OUT_NAMES.search(name):
        return False
    if any(path == d or path.startswith(d + '/') for d in OUT_DIRS) or OUT_ASSETS.search(path) or LINGUISTIC.match(path):
        return False
    m = FRAMEWORK.match(path)
    if m and m.group(1) in EMPTY_FRAMEWORKS and m.group(2) != 'Info.plist':
        return False
    if path.startswith('/Applications/') and path.split('/')[2][:-4] in OUT_APPS:
        return False
    return not path.startswith(('/private/var/staged_system_apps', CACHE)) and path != '/.file'


def prune_strings(path):
    """A .loctable is one property list with every language in it: keep ours."""
    with open(path, 'rb') as f:
        data = plistlib.load(f)
    kept = {k: v for k, v in data.items() if k in LANGUAGES or not isinstance(v, dict) or k == 'LocProvenance'}
    with open(path, 'wb') as f:
        plistlib.dump(kept, f, fmt=plistlib.FMT_BINARY)


def own(path, st):
    os.lchown(path, st.st_uid, st.st_gid)
    if not stat.S_ISLNK(st.st_mode):
        os.chmod(path, stat.S_IMODE(st.st_mode))
        os.utime(path, ns=(st.st_mtime_ns, st.st_mtime_ns))


def copy_tree(source, target, pool, prefix='', filtered=True):
    links, dirs, jobs = {}, [], []

    def one(src, dst, st):
        for attempt in range(6):                        # apfs-fuse: an I/O error now and then, gone the next time
            try:
                shutil.copyfile(src, dst)
                break
            except OSError as error:
                if error.errno != errno.EIO or attempt == 5:
                    raise
        assert os.lstat(dst).st_size == st.st_size, dst
        if dst.endswith('.loctable'):
            try:
                prune_strings(dst)
            except Exception as error:
                print(f'{dst}: kept whole ({error})')
        own(dst, st)

    def walk(directory):
        for entry in sorted(os.scandir(source + directory), key=lambda e: e.name):
            path = directory + '/' + entry.name
            st = entry.stat(follow_symlinks=False)
            if filtered and not wanted(prefix + path, stat.S_ISDIR(st.st_mode)):
                continue
            dst = target + path
            if stat.S_ISDIR(st.st_mode):
                os.makedirs(dst, exist_ok=True)
                dirs.append((dst, st))
                walk(path)
            elif stat.S_ISLNK(st.st_mode):
                if not os.path.lexists(dst):
                    os.symlink(os.readlink(source + path), dst)
                    own(dst, st)
            elif st.st_nlink > 1 and st.st_ino in links:
                jobs.append((links[st.st_ino], dst))
            else:
                links[st.st_ino] = dst
                jobs.append(pool.submit(one, source + path, dst, st))
    os.makedirs(target, exist_ok=True)
    walk('')
    for job in jobs:
        if not isinstance(job, tuple):
            job.result()
    for job in jobs:
        if isinstance(job, tuple):
            os.link(*job)
    for path, st in reversed(dirs):
        own(path, st)
    return len(jobs)


def main():
    system, cryptex_os, cryptex_app, out = (a.rstrip('/') for a in sys.argv[1:5])
    assert os.geteuid() == 0, 'as root: the owners are part of it'
    assert not os.path.exists(out + '/sbin'), out + ' is already there'
    with ThreadPoolExecutor(1) as pool:          # apfs-fuse is not safe with more: an I/O error now and then
        print('system', copy_tree(system, out, pool), flush=True)
        for bundle in sorted(os.listdir(system + '/private/var/staged_system_apps')):
            if bundle[:-4] in STAGED_APPS:
                n = copy_tree(f'{system}/private/var/staged_system_apps/{bundle}', f'{out}/Applications/{bundle}', pool, '/Applications/' + bundle)
                for d, ds, fs in os.walk(f'{out}/Applications/{bundle}'):
                    for x in [d] + [os.path.join(d, f) for f in fs]:
                        os.lchown(x, 0, 0)
                print('app', bundle, n, flush=True)
        for name, source in (('OS', cryptex_os), ('App', cryptex_app)):
            base = f'{out}/private/preboot/Cryptexes/{name}'
            print('cryptex', name, copy_tree(source, base, pool), flush=True)
    # a program may ask for a file of the cryptexes at its old place, before or without them
    linked = 0
    for name in ('OS', 'App'):
        base = f'{out}/private/preboot/Cryptexes/{name}'
        for d, ds, fs in os.walk(base):
            for x in fs + [y for y in ds if os.path.islink(os.path.join(d, y))]:
                src = os.path.join(d, x)
                dst = out + src[len(base):]
                if os.path.lexists(dst):
                    continue
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                if os.path.islink(src):
                    os.symlink(os.readlink(src), dst)
                else:
                    os.link(src, dst)
                linked += 1
    print('files of the cryptexes at their old place:', linked)
    # what a first start of a phone would make (launchd's jobs expect them)
    var = out + '/private/var'
    for path, owner, mode in (('db/diagnostics', 272, 0o751), ('db/uuidtext', 272, 0o755), ('db/diagnostics/timesync', 272, 0o755), ('keybags', 0, 0o700)):
        os.makedirs(f'{var}/{path}', exist_ok=True)
        os.chown(f'{var}/{path}', owner, owner)
        os.chmod(f'{var}/{path}', mode)
        if owner == 272:
            open(f'{var}/{path}/.migrated', 'w').close()
            os.chown(f'{var}/{path}/.migrated', owner, owner)
    with open(var + '/keybags/systembag.kb', 'wb') as f:
        plistlib.dump({'KeyBagKeys': b'SWEET'}, f)
    os.chmod(var + '/keybags/systembag.kb', 0o600)


if __name__ == '__main__':
    main()
