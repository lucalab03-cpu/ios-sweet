// SPDX-License-Identifier: MIT
// Native Metal API frontend over the bridge (bridge/NativeMetalObjects.h): the metal2vulkan runtime on Turnip, on the Adreno 740 through
// NativeAdreno. Same shape as the offline frontend: the device is a dynamically allocated subclass of the target's own _MTLDevice that
// only adds this file's implementations; every other object is an own class answering the Metal protocol methods it implements.
// Every result comes from the runtime and the GPU: a refused call returns nil/NO with the runtime's reason, an encoder call the runtime
// refuses fails its command buffer (status Error, handlers run) instead of being dropped. A selector this frontend does not implement is
// reported through the missing-selector hook before the usual exception, so a hardware run names the gap.
// Shared events work within this process (no cross-process handle yet). Not yet implemented here: heaps, argument buffers, indirect commands, drawables/presentation.
#include <sys/sysctl.h>
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <IOSurface/IOSurfaceRef.h>
#import <objc/runtime.h>
#include <algorithm>
#include <atomic>
#include <functional>
#include <mutex>
#include <unordered_set>
#include <pthread.h>
#include <string>
#include <unordered_map>
#include <vector>
#include <sys/mman.h>
#include <sys/stat.h>
#include <CommonCrypto/CommonDigest.h>
#include <dlfcn.h>
#include <execinfo.h>
#include <mach/mach.h>
#include <mach-o/getsect.h>
#include <unistd.h>
#include <mach-o/loader.h>
#include "bridge/NativeMetalObjects.h"
#include "NativeBridgeMetalFrontend.h"

extern "C" void sys_dcache_flush(void *start, size_t length);

static NmbDevice *gDevice;
static id gDeviceObject;
static uint64_t gRegistryID;
static NSString *gName;
static void (*gMissing)(const char *, const char *);

// What this device has been asked and refused, for the plugin's status line (native_bridge_metal_status): commits, render/compute pipelines made,
// refusals, and the last two refusals' texts. Counters only; nothing here changes a result.
static std::atomic<uint64_t> gCommits,gCommitFailures,gPipelines,gProblems,gCompleted;
// What the render server actually asks of the GPU (int-141: 59 commits in 200 s, and a desktop that behaves like CPU compositing): render passes,
// draws, the pixels of their first colour attachment, compute dispatches, blits and the largest pass (pixels).
static std::atomic<uint64_t> gPasses,gDraws,gPassPixels,gDispatches,gBlits,gBiggestPass,gFullScreenPasses;
// Where the time goes on the CPU side of the bridge: pipeline, library and function creation (count, total and slowest, in microseconds), and the
// last commits with what each held and how long the GPU took (commit to completion).
static uint64_t nowUs() {return clock_gettime_nsec_np(CLOCK_UPTIME_RAW)/1000;}
struct Timed {std::atomic<uint64_t> count{0},total{0},slowest{0};
 void add(uint64_t began){const uint64_t took=nowUs()-began;count++;total+=took;uint64_t seen=slowest.load();while(took>seen && !slowest.compare_exchange_weak(seen,took)){}}};
static Timed gTimePipeline,gTimeLibrary,gTimeFunction,gTimeEncodeToCommit;
static Timed gTimeWaitScheduled,gTimeWaitCompleted;
static Timed gTimeResourceWait;
static std::atomic<uint64_t> gResourceChecks,gResourceSkipped;
static Timed gTimeSurfaceFlush;
static std::atomic<uint64_t> gSurfaceFlushBytes,gSurfaceFlushDuplicates;
static Timed gTimeSurfaceFlushCommit;   // metal19: the whole cleaning of one commit, as the committing thread waits for it
static std::atomic<uint64_t> gSurfaceFlushParallel,gSeedUnchanged,gSeedUnchangedBytes;
static std::atomic<uint64_t> gSurfaceFlushSkipped,gSurfaceFlushSkippedBytes;   // metal14: display surfaces the display cleans itself
struct EncodedWork {uint32_t passes,draws,dispatches,blits;uint64_t pixels;};
struct CommitRecord {uint64_t committedUs=0,callbackUs=0,ageUs=0;int64_t scheduledUs=-1;uint32_t index=0;EncodedWork work={};
 uint64_t submitsAtCommit=0;uint32_t chains=0;};
// PanVK's count of the job chains it sent (sweet.drm.c), looked up once: a commit's "ch" is how many were sent between
// its commit and its completion (commits overlap little: each waits for the one before on the GPU).
static unsigned long long gpuSubmits(void) {
 // The loader opens PanVK RTLD_LOCAL, so RTLD_DEFAULT does not see it (round r: ch0): ask its own image.
 static unsigned long long (*fn)(void)=[]{
  void *image=dlopen("/usr/local/lib/libvulkan_panfrost.dylib",RTLD_NOLOAD|RTLD_LAZY);
  void *f=image?dlsym(image,"sweet_drm_submits"):nullptr;
  if(!f)f=dlsym(RTLD_DEFAULT,"sweet_drm_submits");
  return (unsigned long long (*)(void))f;
 }();
 return fn?fn():0;
}
/*
 * metal52 (2026-12-24): whose bytes a draw's indices are. PanVK turns each vkCmdDrawIndexed into a compute job that looks for the
 * smallest and the largest index before the vertices can run (105 ms of GPU a frame for mtltest3d's 1,203 draws, fetch 97); the
 * processor does it instead where the bytes are there already (tools/panvk-ios/patch-panvk.py, 3p). Only this side knows: each
 * buffer with memory of its own is named to the driver, and so is each command buffer that may write it, from the call that says so
 * until it is over. Anything else (no-copy buffers, heaps, the runtime's own) keeps the GPU's way. Off: SWEET_HOST_INDICES=0 in
 * /var/sweet/panvk.env.
 */
struct IndexCalls {
 void *(*name)(uint64_t address,uint64_t size,bool privateStorage,bool filled)=nullptr;
 void (*gone)(void *)=nullptr;
 void (*writes)(void *,bool begins)=nullptr;
 void (*counts)(uint64_t [4])=nullptr;
};
static const IndexCalls &indexCalls(void) {
 static const IndexCalls calls=[]{
  IndexCalls c;
  void *image=dlopen("/usr/local/lib/libvulkan_panfrost.dylib",RTLD_NOLOAD|RTLD_LAZY);
  c.name=(void *(*)(uint64_t,uint64_t,bool,bool))(image?dlsym(image,"sweet_panvk_buffer"):nullptr);
  c.gone=(void (*)(void *))(image?dlsym(image,"sweet_panvk_buffer_gone"):nullptr);
  c.writes=(void (*)(void *,bool))(image?dlsym(image,"sweet_panvk_buffer_writes"):nullptr);
  c.counts=(void (*)(uint64_t [4]))(image?dlsym(image,"sweet_panvk_index_counts"):nullptr);
  if(!c.name || !c.gone || !c.writes)c={};   // an older PanVK
  return c;
 }();
 return calls;
}
static CommitRecord gCommitRing[32];
static std::mutex gCommitLock;
static std::mutex gProblemLock;
static char gLastProblems[2][200];
static void noteProblem(NSString *what) {
 gProblems++;
 std::lock_guard<std::mutex> lock(gProblemLock);
 memcpy(gLastProblems[1],gLastProblems[0],sizeof gLastProblems[0]);
 strlcpy(gLastProblems[0],what.UTF8String?:"?",sizeof gLastProblems[0]);
}
extern "C" void sm2_logs(const char *);
#define NBLOG(...) do{NSString *nbText=[NSString stringWithFormat:__VA_ARGS__];sm2_logs(nbText.UTF8String);noteProblem(nbText);}while(0)
// The pixel formats textures were asked for (first eight distinct), with how many were refused: native_bridge_metal_formats.
static uint32_t gFormats[8];static unsigned gFormatCount;static std::atomic<uint64_t> gTextureRefusals;
static void noteFormat(uint32_t format,bool made) {
 std::lock_guard<std::mutex> lock(gProblemLock);
 if(!made)gTextureRefusals++;
 for(unsigned i=0;i<gFormatCount;i++)if(gFormats[i]==format)return;
 if(gFormatCount<8)gFormats[gFormatCount++]=format;
}
static NSError *nbError(NSString *why) {
 return [NSError errorWithDomain:@"org.blu-sharky.native-metal" code:-1 userInfo:@{NSLocalizedDescriptionKey:why?:@"refused"}];
}
static NSString *lastError() {return [NSString stringWithUTF8String:nmb_last_error()];}
// The render pipeline journal: one line per render pipeline creation (when, on which thread, how long, the outcome, both functions with
// every constant value, the attachments, blending and vertex descriptor) appended to pipelines.log in the runtime's cache directory, which
// the board log exports with the caches (CacheExport.h): every pipeline a boot made, or was refused, can be made again on the host.
static std::mutex gJournalLock;
static std::string gJournalPath;
static uint64_t gJournalBegan;
static void journal(const std::string &line) {
 if(gJournalPath.empty())return;
 std::lock_guard<std::mutex> lock(gJournalLock);
 if(FILE *f=fopen(gJournalPath.c_str(),"a")){fwrite(line.data(),1,line.size(),f);fputc('\n',f);fclose(f);}
}

// metal5 (2026-12-01): every render pass's attachments, counted by shape: index, size, pixel format, storage mode,
// usage, load and store action, IOSurface or not (metal3: every pass PanVK draws has two colour targets). The counts are
// written to /var/tmp/sweetmtl2-passes.<process>.log every 2048 passes, the 80 commonest shapes.
static std::mutex gPassShapesLock;
static std::unordered_map<std::string,uint64_t> gPassShapes;
static uint64_t gPassShapesSeen;
static void notePassShape(MTLRenderPassDescriptor *d) {
 // metal20: only for a pass study (token "passlog" or /var/sweet/passlog, as PanVK's pass log): 1.6 % of the display
 // thread's own time in metal19's profile went to building these strings for every pass
 static const bool wanted=getenv("SWEET_PASSLOG")!=nullptr||access("/var/sweet/passlog",F_OK)==0;
 if(!wanted)return;
 std::string shape;
 char part[200];
 for(unsigned i=0;i<8;i++) {
  MTLRenderPassColorAttachmentDescriptor *c=d.colorAttachments[i];
  id<MTLTexture> t=c.texture;
  if(!t)continue;
  snprintf(part,sizeof(part),"c%u %lux%lu f%lu s%lu u%lu l%lu st%lu%s%s | ",i,(unsigned long)t.width,(unsigned long)t.height,
   (unsigned long)t.pixelFormat,(unsigned long)t.storageMode,(unsigned long)t.usage,(unsigned long)c.loadAction,(unsigned long)c.storeAction,
   t.iosurface?" surf":"",c.resolveTexture?" resolve":"");
  shape+=part;
 }
 if(id<MTLTexture> t=d.depthAttachment.texture){
  snprintf(part,sizeof(part),"z %lux%lu f%lu s%lu l%lu st%lu | ",(unsigned long)t.width,(unsigned long)t.height,(unsigned long)t.pixelFormat,
   (unsigned long)t.storageMode,(unsigned long)d.depthAttachment.loadAction,(unsigned long)d.depthAttachment.storeAction);
  shape+=part;
 }
 if(id<MTLTexture> t=d.stencilAttachment.texture){
  snprintf(part,sizeof(part),"s %lux%lu f%lu l%lu st%lu | ",(unsigned long)t.width,(unsigned long)t.height,(unsigned long)t.pixelFormat,
   (unsigned long)d.stencilAttachment.loadAction,(unsigned long)d.stencilAttachment.storeAction);
  shape+=part;
 }
 if(d.renderTargetWidth||d.renderTargetHeight){snprintf(part,sizeof(part),"rt %lux%lu ",(unsigned long)d.renderTargetWidth,(unsigned long)d.renderTargetHeight);shape+=part;}
 if(d.imageblockSampleLength||d.threadgroupMemoryLength||d.tileWidth){snprintf(part,sizeof(part),"tile %lux%lu ib%lu tg%lu ",(unsigned long)d.tileWidth,(unsigned long)d.tileHeight,(unsigned long)d.imageblockSampleLength,(unsigned long)d.threadgroupMemoryLength);shape+=part;}
 std::vector<std::pair<uint64_t,std::string>> top;
 {
  std::lock_guard<std::mutex> lock(gPassShapesLock);
  if(gPassShapes.size()<4096||gPassShapes.count(shape))gPassShapes[shape]++;
  if((++gPassShapesSeen&2047)!=0)return;
  for(auto &kv:gPassShapes)top.push_back({kv.second,kv.first});
 }
 std::sort(top.begin(),top.end(),[](const auto &a,const auto &b){return a.first>b.first;});
 char path[300];
 // metal6: one file per abtest phase (SWEET_AB_PHASE, SweetMTLDriver), so a later phase does not overwrite an earlier one.
 const char *phase=getenv("SWEET_AB_PHASE");
 snprintf(path,sizeof(path),"/var/tmp/sweetmtl2-passes.%s%s%s.log",getprogname(),phase?".ab":"",phase?phase:"");
 if(FILE *f=fopen(path,"w")){
  fprintf(f,"%llu passes, %zu shapes (index size format storage usage load store)\n",(unsigned long long)gPassShapesSeen,top.size());
  for(size_t i=0;i<top.size()&&i<80;i++)fprintf(f,"%8llu  %s\n",(unsigned long long)top[i].first,top[i].second.c_str());
  fclose(f);
 }
}

@interface NBObject : NSObject
@property(atomic,copy) NSString *label;
@end
/*
 * A selector no bridge object has. metal16 (fetchult65) answered it 0 / nil in the processes of /var/sweet/lenient alone, and raised
 * everywhere else. metal51 (24 December 2026, round 93): Messages died on one, -[NBLibrary externFunctionNames], asked by Core Image; so
 * it is answered everywhere now, as AdrenoMetal does (MIT), and logged once ("MISSING class -selector
 * (answered 0)"). The objects declare their Metal protocols, so the signature is the protocol's where there is one: a void method takes no
 * return value (setting one raises), a structure is answered with zeros of its own size. respondsToSelector: still says NO, so callers that
 * ask first take their own way. With a file /var/sweet/strict it raises again.
 */
static bool strictProcess() {static const bool strict=!access("/var/sweet/strict",F_OK);return strict;}
static NSMethodSignature *missingSignature() {return strictProcess()?nil:[NSMethodSignature signatureWithObjCTypes:"@@:"];}
static void answerMissing(const char *cls,NSInvocation *invocation) {
 const char *name=sel_getName(invocation.selector);bool first;
 {static std::mutex lock;static std::unordered_set<std::string> seen;std::lock_guard<std::mutex> hold(lock);first=seen.insert(std::string(cls)+" "+name).second;}
 if(first) {
  if(gMissing)gMissing(cls,[[NSString stringWithFormat:@"%s (answered 0)",name] UTF8String]);
  noteProblem([NSString stringWithFormat:@"missing %s %s (answered 0)",cls,name]);
 }
 const NSUInteger length=invocation.methodSignature.methodReturnLength;
 if(!length)return;
 NSMutableData *zeros=[NSMutableData dataWithLength:length];[invocation setReturnValue:zeros.mutableBytes];
}
/*
 * metal19 (fetchult68, Pride 16 of 16 launches): -[MPSCommandBuffer initWithCommandBuffer:] answered nil and MPSAutoCache
 * read 0x18 past it. supportsFeatureSet: answered NO for every set (no legacy set was claimed, the base implementation reading
 * Apple tables this device does not have), which is how Metal Performance Shaders decides whether it runs on a device at all.
 * In a listed process (/var/sweet/featuresets, one name a line, or "all"; without the file: PridePosterExtension) the iOS
 * GPU-family sets are answered as supportsFamily: answers their family (GPUFamily1..5 = Apple1..5): what the device claims
 * anyway, said the old way. The driver logs MPSSupportsMTLDevice there (SweetMTLDriver.mm probe_mps).
 */
extern "C" bool nb_legacy_feature_sets(void) {
 static int answer=-1;
 if(answer>=0)return answer;
 const char *me=getprogname();bool yes=false;
 FILE *f=fopen("/var/sweet/featuresets","r");
 if(!f)yes=me && !strcmp(me,"PridePosterExtension");
 else{char line[128];while(!yes && fgets(line,sizeof line,f)){line[strcspn(line,"\r\n")]=0;yes=line[0] && (!strcmp(line,"all") || (me && !strcmp(line,me)));}fclose(f);}
 answer=yes;return yes;
}
@implementation NBObject
- (id<MTLDevice>)device {return gDeviceObject;}
// Metal SPI (Metal Performance Shaders asks every encoder and command buffer): an identity for its traces.
- (uint64_t)globalTraceObjectID {return (uint64_t)(uintptr_t)self;}
- (NSMethodSignature *)methodSignatureForSelector:(SEL)selector {
 NSMethodSignature *signature=[super methodSignatureForSelector:selector];
 return signature?signature:missingSignature();
}
- (void)forwardInvocation:(NSInvocation *)invocation {
 if(strictProcess())[super forwardInvocation:invocation];else answerMissing(class_getName(object_getClass(self)),invocation);
}
- (void)doesNotRecognizeSelector:(SEL)selector {
 if(gMissing)gMissing(class_getName(object_getClass(self)),sel_getName(selector));
 noteProblem([NSString stringWithFormat:@"missing %s %s",class_getName(object_getClass(self)),sel_getName(selector)]);
 [super doesNotRecognizeSelector:selector];
}
@end

// ---- resources ----
// The wait takes a strong snapshot of already-committed buffers; new commits require the
// caller's usual resource synchronization. Storage dependency checks are in the runtime.
static NSMutableSet *gInFlight;
static void waitForResource(id resource);
// Resource SPI the runtime has no state for: no protected content (Metal's default options), and no owner transfer
// (memory attribution is the kernel driver's, by the importing task), refused as not supported.
#define NB_RESOURCE_SPI \
- (uint64_t)protectionOptions {return 0;} \
- (id<MTLHeap>)heap {return _parentHeap;} \
- (int)setOwnerWithIdentity:(unsigned)identity {(void)identity;return 46; /* KERN_NOT_SUPPORTED */} \
- (void)waitUntilComplete {waitForResource(self);}
@interface NBBuffer : NBObject {
@public
 void *known;   // metal52: its name at the driver (indexCalls), null where it has none
}
@property(nonatomic) NmbBuffer *handle;
@property(nonatomic) MTLResourceOptions options;
@property(nonatomic,copy) void (^deallocator)(void *,NSUInteger);
@property(nonatomic) void *wrapped;
@property(nonatomic) NSUInteger callerLength;   // a no-copy buffer's length as the caller gave it (0: the runtime's)
@property(nonatomic) IOSurfaceRef surfaceOwner; // keeps a shared import's CPU mapping alive
@property(nonatomic,strong) id<MTLHeap> parentHeap;   // the heap that made the buffer, nil otherwise
@property(nonatomic) NSUInteger heapOffset;
@end
@interface NBTexture : NBObject
@property(nonatomic) NmbTexture *handle;
@property(nonatomic) NmbTextureDescriptor descriptor;
@property(nonatomic,strong) NBBuffer *buffer;
@property(nonatomic) IOSurfaceRef surface;
@property(nonatomic) NSUInteger offset,rowBytes;
@property(nonatomic,strong) id<MTLTexture> parent;
@property(nonatomic,strong) id<MTLHeap> parentHeap;
@property(nonatomic) NSUInteger heapOffset;
@end
@implementation NBBuffer
- (void)dealloc {
 const NSUInteger length=_callerLength?_callerLength:nmb_buffer_length(_handle);
 if(known)indexCalls().gone(known);   // before its memory goes to another
 nmb_buffer_release(_handle);
 if(_deallocator)_deallocator(_wrapped,length);
 if(_surfaceOwner)CFRelease(_surfaceOwner);
}
- (NSUInteger)length {return _callerLength?_callerLength:nmb_buffer_length(_handle);}
- (void *)contents {return nmb_buffer_contents(_handle);}
- (uint64_t)gpuAddress {return nmb_buffer_gpu_address(_handle);}
- (MTLResourceOptions)resourceOptions {return _options;}
- (MTLStorageMode)storageMode {return (MTLStorageMode)((_options&MTLResourceStorageModeMask)>>MTLResourceStorageModeShift);}
- (MTLCPUCacheMode)cpuCacheMode {return (MTLCPUCacheMode)((_options&MTLResourceCPUCacheModeMask)>>MTLResourceCPUCacheModeShift);}
- (MTLHazardTrackingMode)hazardTrackingMode {return (MTLHazardTrackingMode)((_options&MTLResourceHazardTrackingModeMask)>>MTLResourceHazardTrackingModeShift);}
- (void)didModifyRange:(NSRange)range {(void)range;}
- (MTLPurgeableState)setPurgeableState:(MTLPurgeableState)state {
 const uint64_t answer=nmb_buffer_set_purgeable_state(_handle,state);
 if(!answer)NBLOG(@"native-metal: buffer setPurgeableState refused: %@",lastError());
 return (MTLPurgeableState)answer;
}
- (NSUInteger)allocatedSize {return nmb_buffer_length(_handle);}
- (IOSurfaceRef)iosurface {return nullptr;}   // a buffer is never the backing of a surface here (surfaces back textures)
NB_RESOURCE_SPI
@end
// metal52: tells the driver of a buffer with memory of its own, so that the processor may measure the indices in it
static void named(NBBuffer *buffer,bool filled) {
 const IndexCalls &calls=indexCalls();
 const MTLStorageMode mode=buffer.storageMode;
 if(!calls.name || (mode!=MTLStorageModeShared && mode!=MTLStorageModePrivate))return;
 const uint64_t address=nmb_buffer_vulkan_address(buffer.handle);
 if(address)buffer->known=calls.name(address,nmb_buffer_length(buffer.handle),mode==MTLStorageModePrivate,filled);
}
// Reuse only an import still held by a texture/view or pending command. Weak
// values never extend a GPU allocation's lifetime. The strong buffer snapshot
// and its retained surface prevent object/address reuse during a hit. A new
// mapping, allocation identity or size needs a separate import; ordinary
// caller-owned no-copy buffers do not enter this cache.
static NSMapTable<NSValue *,NBBuffer *> *gSurfaceImports;
static std::mutex gSurfaceImportLock;
static NBBuffer *surfaceBuffer(IOSurfaceRef surface,void *base,size_t bytes) {
 struct Key {uint64_t identity,address,bytes;};
 const Key value={IOSurfaceGetID(surface),(uintptr_t)base,bytes};
 NSValue *key=value.identity?[NSValue valueWithBytes:&value objCType:@encode(Key)]:nil;
 std::lock_guard<std::mutex> lock(gSurfaceImportLock);
 if(!gSurfaceImports)gSurfaceImports=[NSMapTable strongToWeakObjectsMapTable];
 NBBuffer *buffer=key?[gSurfaceImports objectForKey:key]:nil;
 if(buffer)return buffer;
 NmbBuffer *handle=nmb_buffer_new_no_copy(gDevice,base,bytes,MTLResourceStorageModeShared);
 if(!handle){NBLOG(@"native-metal: surface import refused: %@",lastError());return nil;}
 buffer=[NBBuffer new];buffer.handle=handle;buffer.options=MTLResourceStorageModeShared;
 buffer.surfaceOwner=(IOSurfaceRef)CFRetain(surface);
 if(key) {
  // Bound metadata without retaining old frames. Evicting an association is
  // harmless: its owners still retain the actual import until their own end.
  if(gSurfaceImports.count>=256) {
   for(NSValue *old in gSurfaceImports.keyEnumerator.allObjects)
    if(![gSurfaceImports objectForKey:old])[gSurfaceImports removeObjectForKey:old];
   if(gSurfaceImports.count>=256)[gSurfaceImports removeObjectForKey:gSurfaceImports.keyEnumerator.nextObject];
  }
  [gSurfaceImports setObject:buffer forKey:key];
 }
 return buffer;
}
/*
 * metal14 (fetchult62): with XR10 (metal13, xr10.allow) AegirPoster gets past its abort and makes its pipelines, but metal2vulkan has
 * no extended-range format (a21s-ios27, boot C: "NotImplemented(Format)"). As their SWEET_MTL2_DEXR=2: BGRA10_XR (552/553) and BGR10_XR
 * (554/555) are held as BGRA8Unorm(_sRGB) in textures of device memory only (an IOSurface's or a buffer's layout is not ours to
 * change), in views of them and in render pipelines' colour attachments; values past 1.0 are clamped (the panel shows 8 bits
 * anyway). Only in a process given XR10; /var/sweet/nodexr turns it off.
 */
static bool xr10Allowed();
static int gDexr=-1;
static MTLPixelFormat dexr(MTLPixelFormat f) {
 if(gDexr<0)gDexr=xr10Allowed() && access("/var/sweet/nodexr",F_OK)!=0;
 if(!gDexr)return f;
 switch((unsigned long)f){case 552:case 554:return MTLPixelFormatBGRA8Unorm;case 553:case 555:return MTLPixelFormatBGRA8Unorm_sRGB;default:return f;}
}
/*
 * metal17 (fetchult66): PridePosterExtension asks for 2x multisampling (a render pipeline of rasterSampleCount 2 over
 * BGRA8Unorm_sRGB), which the Mali has not got (Vulkan sample counts 1 and 4): "render pipeline refused (#1):
 * RasterSampleCount ... FramebufferColorSampleCount(2)", and the client gets nil. Where the device has no 2x and has 4x,
 * 2 is held as 4 everywhere a sample count is given (textures, render pipelines, a pass's default), so they stay
 * consistent; the resolve gives the same single-sample result. /var/sweet/nomsaa4 turns it off.
 */
static NSUInteger heldSamples(NSUInteger n) {
 static int remap=-1;
 if(n!=2)return n;
 if(remap<0 && gDeviceObject) {
  // the device's answer for 2 comes from sampled-image counts; the refusal was the framebuffer's: 4x supported is enough
  const bool two=gDeviceObject && [gDeviceObject supportsTextureSampleCount:2],four=gDeviceObject && [gDeviceObject supportsTextureSampleCount:4];
  remap=four && access("/var/sweet/nomsaa4",F_OK)!=0;
  char line[128];snprintf(line,sizeof line,"metal17: 2x multisampling %s (the device answers 2x %d, 4x %d)",remap?"held as 4x":"as asked",two,four);sm2_logs(line);
 }
 return remap>0?4:n;
}
// metal50: a texture's or a view's swizzle as the bridge takes it (bit 32: there is one).
static uint64_t packedSwizzle(MTLTextureSwizzleChannels s) {
 if(s.red==MTLTextureSwizzleRed && s.green==MTLTextureSwizzleGreen && s.blue==MTLTextureSwizzleBlue && s.alpha==MTLTextureSwizzleAlpha)return 0;
 return (1ull<<32)|(uint64_t)s.red|((uint64_t)s.green<<8)|((uint64_t)s.blue<<16)|((uint64_t)s.alpha<<24);
}
static bool textureDescriptor(MTLTextureDescriptor *d,NmbTextureDescriptor *out,bool deviceMemory=false) {
 if(!d)return false;
 const MTLPixelFormat held=deviceMemory?dexr(d.pixelFormat):d.pixelFormat;
 if(held!=d.pixelFormat) {
  static std::atomic<int> said{0};
  if(said++<8){char line[160];snprintf(line,sizeof line,"metal14: a %lux%lu texture of format %lu is held as %lu (no XR format here)",
   (unsigned long)d.width,(unsigned long)d.height,(unsigned long)d.pixelFormat,(unsigned long)held);sm2_logs(line);}
 }
 const uint64_t usage=(uint64_t)d.usage|(held!=d.pixelFormat?(uint64_t)MTLTextureUsagePixelFormatView:0ULL);
 *out={(uint64_t)d.textureType,(uint64_t)held,d.width,d.height,d.depth,d.mipmapLevelCount,heldSamples(d.sampleCount),d.arrayLength,usage,(uint64_t)d.resourceOptions,packedSwizzle(d.swizzle)};
 return true;
}
@implementation NBTexture
- (void)dealloc {nmb_texture_release(_handle);if(_surface)CFRelease(_surface);}
- (MTLTextureType)textureType {return (MTLTextureType)_descriptor.type;}
- (MTLPixelFormat)pixelFormat {return (MTLPixelFormat)_descriptor.format;}
- (NSUInteger)width {return _descriptor.width;}
- (NSUInteger)height {return _descriptor.height;}
- (NSUInteger)depth {return _descriptor.depth;}
- (NSUInteger)mipmapLevelCount {return _descriptor.levels;}
- (NSUInteger)sampleCount {return _descriptor.samples;}
- (NSUInteger)arrayLength {return _descriptor.array_length;}
- (MTLTextureUsage)usage {return (MTLTextureUsage)_descriptor.usage;}
- (MTLResourceOptions)resourceOptions {return (MTLResourceOptions)_descriptor.options;}
- (MTLStorageMode)storageMode {return (MTLStorageMode)((_descriptor.options&MTLResourceStorageModeMask)>>MTLResourceStorageModeShift);}
- (MTLCPUCacheMode)cpuCacheMode {return (MTLCPUCacheMode)((_descriptor.options&MTLResourceCPUCacheModeMask)>>MTLResourceCPUCacheModeShift);}
- (BOOL)isFramebufferOnly {return NO;}
- (IOSurfaceRef)iosurface {return _surface;}
- (NSUInteger)iosurfacePlane {return 0;}
- (id<MTLBuffer>)buffer {return _surface?nil:(id<MTLBuffer>)_buffer;}
- (NSUInteger)bufferOffset {return _offset;}
- (NSUInteger)bufferBytesPerRow {return _rowBytes;}
- (id<MTLTexture>)parentTexture {return _parent;}
- (NSUInteger)rotation {return 0;}
- (MTLPurgeableState)setPurgeableState:(MTLPurgeableState)state {
 const uint64_t answer=nmb_texture_set_purgeable_state(_handle,state);
 if(!answer)NBLOG(@"native-metal: texture setPurgeableState refused: %@",lastError());
 return (MTLPurgeableState)answer;
}
NB_RESOURCE_SPI
- (id<MTLTexture>)view:(NmbTexture *)handle {
 if(!handle){NBLOG(@"native-metal: texture view refused: %@",lastError());return nil;}
 NBTexture *view=[NBTexture new];view.handle=handle;NmbTextureDescriptor descriptor;nmb_texture_describe(handle,&descriptor);view.descriptor=descriptor;
 view.parent=(id<MTLTexture>)self;view.buffer=_buffer;view.offset=_offset;view.rowBytes=_rowBytes;
 if(_surface)view.surface=(IOSurfaceRef)CFRetain(_surface);
 return (id<MTLTexture>)view;
}
- (id<MTLTexture>)newTextureViewWithPixelFormat:(MTLPixelFormat)format {
 if(!_surface && !_buffer)format=dexr(format);   // metal14: an XR view of a held texture
 return [self view:nmb_texture_new_view(_handle,format,0,nullptr,nullptr,true)];
}
- (id<MTLTexture>)newTextureViewWithPixelFormat:(MTLPixelFormat)format textureType:(MTLTextureType)type levels:(NSRange)levels slices:(NSRange)slices {
 const uint64_t l[2]={levels.location,levels.length},s[2]={slices.location,slices.length};
 if(!_surface && !_buffer)format=dexr(format);
 return [self view:nmb_texture_new_view(_handle,format,type,l,s,false)];
}
- (void)replaceRegion:(MTLRegion)r mipmapLevel:(NSUInteger)level slice:(NSUInteger)slice withBytes:(const void *)bytes bytesPerRow:(NSUInteger)row bytesPerImage:(NSUInteger)image {
 const uint64_t region[6]={r.origin.x,r.origin.y,r.origin.z,r.size.width,r.size.height,r.size.depth};
 const uint64_t length=(r.size.depth>1?image*(r.size.depth-1):0)+row*r.size.height;
 if(!nmb_texture_replace(_handle,region,level,slice,bytes,row,image,length))NBLOG(@"native-metal: replaceRegion refused: %@",lastError());
}
- (void)replaceRegion:(MTLRegion)r mipmapLevel:(NSUInteger)level withBytes:(const void *)bytes bytesPerRow:(NSUInteger)row {
 [self replaceRegion:r mipmapLevel:level slice:0 withBytes:bytes bytesPerRow:row bytesPerImage:row*r.size.height];
}
- (void)getBytes:(void *)bytes bytesPerRow:(NSUInteger)row bytesPerImage:(NSUInteger)image fromRegion:(MTLRegion)r mipmapLevel:(NSUInteger)level slice:(NSUInteger)slice {
 const uint64_t region[6]={r.origin.x,r.origin.y,r.origin.z,r.size.width,r.size.height,r.size.depth};
 const uint64_t length=(r.size.depth>1?image*(r.size.depth-1):0)+row*r.size.height;
 if(!nmb_texture_get_bytes(_handle,bytes,row,image,length,region,level,slice))NBLOG(@"native-metal: getBytes refused: %@",lastError());
}
- (void)getBytes:(void *)bytes bytesPerRow:(NSUInteger)row fromRegion:(MTLRegion)r mipmapLevel:(NSUInteger)level {
 [self getBytes:bytes bytesPerRow:row bytesPerImage:row*r.size.height fromRegion:r mipmapLevel:level slice:0];
}
@end
// A command can use many independent imports/views of one IOSurface. Their
// owners keep the mapping live through this phase. Maintain each exact CPU
// range once; no address identity or decision is carried into another phase
// or command, and distinct/partially overlapping ranges retain their calls.
//
// 2026-11-25 (kernel patch 0151): the kernel no longer cleans every imported page around every SUBMIT and wait for this
// process (SWEET_MALI_SELF_COHERENT=1, mode 3), so every host range a command can touch is maintained here: the
// surfaces, and the caller's no-copy buffers and buffers over surfaces among the command's resources (directly, or
// under a texture made on such a buffer). Buffers the runtime made itself are write-combined and need nothing.
static void hostBufferRange(std::vector<std::pair<uintptr_t,size_t>> &ranges,NBBuffer *buffer) {
 if(!buffer || !(buffer.wrapped || buffer.surfaceOwner))return;
 void *contents=nmb_buffer_contents(buffer.handle);const size_t length=nmb_buffer_length(buffer.handle);
 if(contents && length)ranges.emplace_back(reinterpret_cast<uintptr_t>(contents),length);
}
// 2026-11-25 11:37 (payload-r): backboardd crashed in sys_dcache_flush from finish(), at the first address past a mapping
// (far 0x10a304000, mapping 0x10a2e0000-0x10a304000): a range here ran past what is mapped. Only the mapped, readable
// part of each range is cleaned now, region by region (vm_region_64), and a hole ends the range.
static std::atomic<uint64_t> gFlushClamped;
static void flushMapped(uintptr_t start,size_t length) {
 const uintptr_t end=start+length;
 uintptr_t at=start;
 while(at<end) {
  vm_address_t region=(vm_address_t)at;vm_size_t size=0;
  vm_region_basic_info_data_64_t info;mach_msg_type_number_t count=VM_REGION_BASIC_INFO_COUNT_64;mach_port_t object=MACH_PORT_NULL;
  if(vm_region_64(mach_task_self(),&region,&size,VM_REGION_BASIC_INFO_64,(vm_region_info_t)&info,&count,&object)!=KERN_SUCCESS){gFlushClamped++;return;}
  if(object!=MACH_PORT_NULL)mach_port_deallocate(mach_task_self(),object);
  if((uintptr_t)region>at || !(info.protection&VM_PROT_READ)){gFlushClamped++;return;}
  const uintptr_t stop=std::min<uintptr_t>(end,(uintptr_t)region+(uintptr_t)size);
  sys_dcache_flush(reinterpret_cast<void *>(at),stop-at);
  at=stop;
 }
}
/*
 * metal14 (fetchult62: backboardd cleaned and invalidated ~45 MB of surfaces a frame, 56 GB in one run, 5.4 s of its CPU):
 *  - at completion only what the GPU may have written is invalidated (render targets, blit textures, textures bound to a
 *    compute encoder or made for shader writes): a surface the GPU only sampled is unchanged in memory, and the CPU's
 *    view of it with it;
 *  - the surfaces the display shows are left alone at commit and at completion, where the kernel says it cleans and
 *    invalidates each row itself just before reading it (0180, sysctl sweetmali.fbcaps bit 0): a target of this command
 *    buffer whose surface is one of the last four swapped (the kernel's list) or one of the panel-sized shadows drawn
 *    here, and which has the display's size. The CPU never writes those, so it has nothing to clean in them.
 * /var/sweet/flushall: every surface as before.
 */
static unsigned displaySurfaceIds(uint32_t *ids,unsigned max,uint32_t sizes[4]);
/*
 * metal18 (fps, fetchult67): the commit-time cleaning of every surface a command buffer uses cost backboardd 9.1 s of CPU
 * in 250 s (96.8 GB cleaned, ~15 surfaces and ~16 MB a command buffer), on CoreAnimation's display thread. It is needed
 * only for what the CPU wrote since the last clean (CPU -> memory, for the GPU to read); a surface the CPU writes is
 * locked and unlocked for writing, which bumps its seed. With SWEET_SEEDSKIP (abtest token "seedskip") or
 * /var/sweet/seedskip, a surface whose seed is the one it had at its last clean is not cleaned again (keyed by its id,
 * address and size, so a new surface reusing an id is not taken for the old one). Cleaning after the GPU wrote
 * (completion) is unchanged.
 */
namespace {
std::mutex gSeedLock;
std::unordered_map<uint64_t,uint32_t> gSeeds;
std::atomic<uint64_t> gSeedSkipped{0},gSeedSkippedBytes{0};
std::atomic<uint64_t> gSeedFirst{0},gSeedChanged{0},gSeedFirstBytes{0},gSeedChangedBytes{0};   // metal19
}
static bool seedSkip() {
 static int on=-1;
 if(on<0){on=getenv("SWEET_SEEDSKIP")!=nullptr || access("/var/sweet/seedskip",F_OK)==0;
  char line[96];snprintf(line,sizeof line,"metal18: surfaces cleaned at commit only when the CPU wrote them: %s",on?"yes (seedskip)":"no");sm2_logs(line);}
 return on>0;
}
/*
 * metal19 (fetchult68: 446 surfaces left of ~30000 cleaned, 24 MB and 2.4 ms of the display thread a command buffer): the
 * misses counted apart -- a surface seen for the first time (its id, address or size new: a wrapping at a new address
 * would look new every frame) or one whose seed changed (written by the CPU) -- to know which to go after. The key keeps
 * the address: ids come back after 4095 surfaces (0046), and a new surface on an old id must not be taken for the old one.
 */
static bool seedUnchanged(IOSurfaceRef surface) {
 const size_t size=IOSurfaceGetAllocSize(surface);
 const uint64_t key=((uint64_t)IOSurfaceGetID(surface)<<32)^(uint64_t)(uintptr_t)IOSurfaceGetBaseAddress(surface)^((uint64_t)size<<12);
 const uint32_t seed=IOSurfaceGetSeed(surface);
 std::lock_guard<std::mutex> lock(gSeedLock);
 auto it=gSeeds.find(key);
 if(it!=gSeeds.end() && it->second==seed)return true;
 if(it==gSeeds.end()){gSeedFirst++;gSeedFirstBytes+=size;}else{gSeedChanged++;gSeedChangedBytes+=size;}
 if(gSeeds.size()>4096)gSeeds.clear();
 gSeeds[key]=seed;
 return false;
}
static void flushSurfaces(NSSet *surfaces,NSSet *owners,NSSet *written) {
 if(!surfaces.count && !owners.count)return;
 const bool skipBySeed=seedSkip();
 std::vector<std::pair<uintptr_t,size_t>> ranges;
 ranges.reserve(surfaces.count+owners.count);
 uint32_t shown[16],sizes[4]={};const unsigned nShown=written.count?displaySurfaceIds(shown,16,sizes):0;
 for(NBTexture *texture in surfaces)if(texture.surface) {
  if(nShown && [written containsObject:texture] &&
     ((texture.width==sizes[2] && texture.height==sizes[3]) || (texture.width==sizes[0] && texture.height==sizes[1]))) {
   const uint32_t sid=IOSurfaceGetID(texture.surface);bool isShown=false;
   for(unsigned i=0;i<nShown;i++)isShown|=shown[i]==sid;
   if(isShown){gSurfaceFlushSkipped++;gSurfaceFlushSkippedBytes+=IOSurfaceGetAllocSize(texture.surface);continue;}
  }
  // metal18: seedskip; metal19: the seeds are looked at every time (counted: unchanged, first seen, changed), skipped only with seedskip
  if(seedUnchanged(texture.surface)) {
   gSeedUnchanged++;gSeedUnchangedBytes+=IOSurfaceGetAllocSize(texture.surface);
   if(skipBySeed){gSeedSkipped++;gSeedSkippedBytes+=IOSurfaceGetAllocSize(texture.surface);continue;}
  }
  ranges.emplace_back(reinterpret_cast<uintptr_t>(IOSurfaceGetBaseAddress(texture.surface)),IOSurfaceGetAllocSize(texture.surface));
 }
 for(id owner in owners) {
  if([owner isKindOfClass:[NBBuffer class]])hostBufferRange(ranges,(NBBuffer *)owner);
  else if([owner isKindOfClass:[NBTexture class]] && !((NBTexture *)owner).surface)hostBufferRange(ranges,((NBTexture *)owner).buffer);
 }
 if(ranges.empty())return;
 std::sort(ranges.begin(),ranges.end());
 const auto last=std::unique(ranges.begin(),ranges.end());
 gSurfaceFlushDuplicates+=(uint64_t)(ranges.end()-last);
 /*
  * metal19 (fps, fetchult68: ~24 MB cleaned a command buffer, 2.4 ms of CoreAnimation's display thread, about half its time in
  * commit): shared among the cores. A clean by address (DC CIVAC, to the point of coherency) reaches every core's cache, so
  * any core can do any part: the ranges in pieces of at most 1 MB, by dispatch_apply on the caller's thread and the global
  * queue's. /var/sweet/flushserial or the abtest token "flushserial" (SWEET_FLUSH_SERIAL): one thread, as before.
  */
 static int serial=-1;
 if(serial<0)serial=getenv("SWEET_FLUSH_SERIAL")!=nullptr || access("/var/sweet/flushserial",F_OK)==0;
 uint64_t total=0;
 for(auto it=ranges.begin();it!=last;++it)total+=it->second;
 const uint64_t commitBegan=nowUs();
 if(!serial && total>=(2u<<20)) {
  std::vector<std::pair<uintptr_t,size_t>> pieces;
  pieces.reserve((size_t)(total>>20)+(size_t)(last-ranges.begin())+1);
  for(auto it=ranges.begin();it!=last;++it)
   for(size_t done=0;done<it->second;done+=(1u<<20))pieces.emplace_back(it->first+done,std::min<size_t>(1u<<20,it->second-done));
  const std::pair<uintptr_t,size_t> *list=pieces.data();
  dispatch_apply(pieces.size(),DISPATCH_APPLY_AUTO,^(size_t i){flushMapped(list[i].first,list[i].second);});
  for(auto it=ranges.begin();it!=last;++it)gSurfaceFlushBytes+=it->second;
  gTimeSurfaceFlush.add(commitBegan);gSurfaceFlushParallel++;
 } else {
  for(auto it=ranges.begin();it!=last;++it) {
   const uint64_t began=nowUs();
   flushMapped(it->first,it->second);
   gSurfaceFlushBytes+=it->second;gTimeSurfaceFlush.add(began);
  }
 }
 gTimeSurfaceFlushCommit.add(commitBegan);
}
// metal52: a texture over the buffer may be written by any pass or blit that names the texture alone
static void writtenThroughTexture(NBBuffer *buffer) {if(buffer->known)indexCalls().writes(buffer->known,true);}
static NBTexture *textureOnBuffer(NBBuffer *buffer,MTLTextureDescriptor *d,NSUInteger offset,NSUInteger row,bool surface) {
 NmbTextureDescriptor descriptor;if(!buffer || !textureDescriptor(d,&descriptor))return nil;
 NmbTexture *handle=nmb_texture_new_on_buffer(buffer.handle,&descriptor,offset,row,surface);
 if(!handle){NBLOG(@"native-metal: texture over buffer refused: %@",lastError());return nil;}
 writtenThroughTexture(buffer);
 NBTexture *texture=[NBTexture new];texture.handle=handle;nmb_texture_describe(handle,&descriptor);texture.descriptor=descriptor;
 texture.buffer=buffer;texture.offset=offset;texture.rowBytes=row;return texture;
}
@implementation NBBuffer (Textures)
- (id<MTLTexture>)newTextureWithDescriptor:(MTLTextureDescriptor *)d offset:(NSUInteger)offset bytesPerRow:(NSUInteger)row {
 return (id<MTLTexture>)textureOnBuffer(self,d,offset,row,false);
}
- (id<MTLTexture>)newLinearTextureWithDescriptor:(MTLTextureDescriptor *)d offset:(NSUInteger)offset bytesPerRow:(NSUInteger)row bytesPerImage:(NSUInteger)image {
 NmbTextureDescriptor descriptor;if(!textureDescriptor(d,&descriptor))return nil;
 NmbTexture *handle=nmb_texture_new_linear(self.handle,&descriptor,offset,row,image);
 if(!handle){NBLOG(@"native-metal: linear texture refused: %@",lastError());return nil;}
 writtenThroughTexture(self);
 NBTexture *texture=[NBTexture new];texture.handle=handle;nmb_texture_describe(handle,&descriptor);texture.descriptor=descriptor;
 texture.buffer=self;texture.offset=offset;texture.rowBytes=row;return (id<MTLTexture>)texture;
}
@end

// ---- libraries, functions, states ----
@interface NBLibrary : NBObject
@property(nonatomic) NmbLibrary *handle;
@property(nonatomic,strong) id storage;   // metal51: what keeps the metallib's bytes, its functions' bitcode, for stitching
@property(nonatomic) const uint8_t *bytes;
@property(nonatomic) size_t length;
@end
@interface NBFunction : NBObject
@property(nonatomic) NmbFunction *handle;
@property(nonatomic,copy) NSString *name;
@property(nonatomic) MTLFunctionType functionType;
@property(nonatomic) std::string constantsText;   // name:type:hex of each constant value it was specialized with (the journal's)
@property(nonatomic,strong) NBLibrary *library;   // metal51: where its bitcode lies
@end
// metal51: a Core Image kernel of a kernel library, by name (NativeBridgeMetalMore.inc)
static NBFunction *ciKernelFunction(NBLibrary *library,NSString *name);
static MTLFunctionType functionTypeOf(NBLibrary *library,NSString *name,const NmbFunction *handle);
static void libraryAirBytes(NBLibrary *library,id storage,const void *bytes,size_t length);
@implementation NBFunction
- (void)dealloc {if(_handle)nmb_function_release(_handle);}
- (MTLFunctionOptions)options {return MTLFunctionOptionNone;}
// metal14: the rest of MTLFunction, now that the class says it conforms (native_bridge_metal_open): Metal logged "vertexFunction is not
// a MTLFunction." and "fragmentFunction is not a MTLFunction." (NSLog) at every pipeline descriptor (AegirPoster: 618 in 54 launches).
// metal50: patches, attributes, constants and argument encoders are in NativeBridgeMetalMore.inc.
@end
// The target's own accessors of MTLFunctionConstantValues (as the offline frontend reads them); their ABI is checked before any call.
@interface MTLFunctionConstantValues (NBOriginalConstantAccess)
- (NSArray *)newIndexedConstantArray;
- (NSArray *)newNamedConstantArray;
@end
@protocol NBOriginalConstantValue
- (NSUInteger)dataType;
- (void *)data;
- (NSUInteger)index;
- (NSString *)name;
@end
static bool methodABI(id object,SEL selector,const char *encoding) {
 Method method=class_getInstanceMethod(object_getClass(object),selector);
 return method && !strcmp(method_getTypeEncoding(method),encoding);
}
// Bytes of a function constant of MTLDataType `type`: lanes packed tightly, as metal2vulkan takes them (its CLI: bool3 = 3 bytes).
// 3-wide vectors added for iOS 16, whose QuartzCore specialises fixed_frag with uchar3 fc_color_opcodes0/1 (MTLDataTypeUChar3).
static uint64_t constantBytes(uint64_t type) {
 switch(type) {
  case 5:case 31:case 35:return 12;	/* float3, int3, uint3 */
  case 18:case 39:case 43:return 6;	/* half3, short3, ushort3 */
  case 47:case 51:case 55:return 3;	/* char3, uchar3, bool3 */
  case 83:case 87:return 24;		/* long3, ulong3 */
  case 3:case 29:case 33:return 4;
  case 4:case 30:case 34:return 8;
  case 6:case 32:case 36:return 16;
  case 16:case 37:case 41:return 2;
  case 17:case 38:case 42:return 4;
  case 19:case 40:case 44:return 8;
  case 45:case 49:case 53:return 1;
  case 46:case 50:case 54:return 2;
  case 48:case 52:case 56:return 4;
  case 81:case 85:return 8;
  case 82:case 86:return 16;
  case 84:case 88:return 32;
  default:return 0;
 }
}
static std::string quartzCoreCallers();
@implementation NBLibrary
- (void)dealloc {nmb_library_release(_handle);}
- (id<MTLFunction>)newFunctionWithName:(NSString *)name constantValues:(MTLFunctionConstantValues *)values error:(NSError **)error {
 if(NBFunction *kernel=ciKernelFunction(self,name)){if(error)*error=nil;return (id<MTLFunction>)kernel;}
 if(!name || !values || !methodABI(values,@selector(newIndexedConstantArray),"@16@0:8") || !methodABI(values,@selector(newNamedConstantArray),"@16@0:8")) {
  NBLOG(@"native-metal: %@: unqualified function constant values (%s)",name,values?object_getClassName(values):"nil");
  if(error)*error=nbError(@"unqualified function constant values");return nil;
 }
 MTLFunctionConstantValues *snapshot=[values copy];
 NSArray *indexed=[snapshot newIndexedConstantArray],*named=[snapshot newNamedConstantArray];
 std::vector<NmbConstant> constants;
 for(unsigned group=0;group<2;group++)for(id value in (group?named:indexed)) {
  if(!methodABI(value,@selector(dataType),"Q16@0:8") || !methodABI(value,@selector(data),"^v16@0:8") ||
     !methodABI(value,group?@selector(name):@selector(index),group?"@16@0:8":"Q16@0:8")) {
   NBLOG(@"native-metal: %@: unqualified constant value ABI (%s)",name,object_getClassName(value));
   if(error)*error=nbError(@"unqualified constant value ABI");return nil;
  }
  id<NBOriginalConstantValue> v=value;
  const uint64_t bytes=constantBytes(v.dataType);
  if(!bytes || !v.data){NBLOG(@"native-metal: %@: constant type %lu is not qualified",name,(unsigned long)v.dataType);
   if(error)*error=nbError([NSString stringWithFormat:@"constant type %lu is not qualified",(unsigned long)v.dataType]);return nil;}
  constants.push_back({v.dataType,group?0:v.index,group?v.name.UTF8String:nullptr,v.data,bytes});
 }
 std::string text;
 for(const NmbConstant &c:constants) {
  char head[32];if(!c.name)snprintf(head,sizeof head,"#%llu",(unsigned long long)c.index);
  text+=text.empty()?"":" ";text+=c.name?c.name:head;snprintf(head,sizeof head,":%llu:",(unsigned long long)c.type);text+=head;
  for(uint64_t i=0;i<c.length;i++){snprintf(head,sizeof head,"%02x",((const uint8_t *)c.bytes)[i]);text+=head;}
 }
 const uint64_t functionBegan=nowUs();
 NmbFunction *handle=nmb_function_new_specialized(_handle,name.UTF8String,constants.data(),(uint32_t)constants.size());gTimeFunction.add(functionBegan);
 // One S line per specialization (int-155: every QuartzCore pipeline was made on its draw, and a refused generic function would leave its
 // generic pipeline unmade without a word): the function, its constants, the time, the refusal and QuartzCore's callers.
 if(!gJournalPath.empty()) {
  char head[96];snprintf(head,sizeof head,"S t=%llu us=%llu ok=%d name=",(unsigned long long)((functionBegan-gJournalBegan)/1000),
      (unsigned long long)(nowUs()-functionBegan),handle?1:0);
  journal(head+std::string(name.UTF8String?:"?")+" k="+text+(handle?std::string():" err="+std::string(lastError().UTF8String?:"?"))+" | "+quartzCoreCallers());
 }
 if(!handle){
  noteProblem([NSString stringWithFormat:@"specialized function %@: %@",name,lastError()]);
  if(error)*error=nbError([NSString stringWithFormat:@"specialized function: %@",lastError()]);return nil;
 }
 NBFunction *function=[NBFunction new];function.handle=handle;function.name=name;function.functionType=functionTypeOf(self,name,handle);
 function.library=self;function.constantsText=text;if(error)*error=nil;return (id<MTLFunction>)function;
}
- (void)newFunctionWithName:(NSString *)name constantValues:(MTLFunctionConstantValues *)values completionHandler:(void (^)(id<MTLFunction>,NSError *))handler {
 NSError *error=nil;id<MTLFunction> function=[self newFunctionWithName:name constantValues:values error:&error];
 handler(function,error);
}
- (MTLLibraryType)type {return MTLLibraryTypeExecutable;}
// The descriptor's name and constants; its specialized name only labels Metal's function and its options ask for compile-time work the
// runtime does when the function is made.
- (id<MTLFunction>)newFunctionWithDescriptor:(MTLFunctionDescriptor *)d error:(NSError **)error {
 if(!d.name){if(error)*error=nbError(@"a function name is required");return nil;}
 if(d.constantValues)return [self newFunctionWithName:d.name constantValues:d.constantValues error:error];
 id<MTLFunction> function=[self newFunctionWithName:d.name];
 if(!function){if(error)*error=nbError([NSString stringWithFormat:@"function %@: %@",d.name,lastError()]);return nil;}
 if(error)*error=nil;return function;
}
- (NSArray<NSString *> *)functionNames {
 NSMutableArray *names=[NSMutableArray array];
 for(uint32_t i=0,n=nmb_library_function_count(_handle);i<n;i++) {
  char name[256];nmb_library_function_name(_handle,i,name,sizeof name);[names addObject:[NSString stringWithUTF8String:name]];
 }
 return names;
}
- (id<MTLFunction>)newFunctionWithName:(NSString *)name {
 const uint64_t functionBegan=nowUs();
 if(NBFunction *kernel=ciKernelFunction(self,name))return (id<MTLFunction>)kernel;
 NmbFunction *handle=name?nmb_function_new(_handle,name.UTF8String):nullptr;gTimeFunction.add(functionBegan);
 if(!handle)return nil;
 NBFunction *function=[NBFunction new];function.handle=handle;function.name=name;function.functionType=functionTypeOf(self,name,handle);
 function.library=self;return (id<MTLFunction>)function;
}
@end
@interface NBComputePipeline : NBObject
@property(nonatomic) NmbComputePipeline *handle;
@end
@implementation NBComputePipeline
- (void)dealloc {nmb_compute_pipeline_release(_handle);}
- (NSUInteger)maxTotalThreadsPerThreadgroup {return nmb_compute_pipeline_max_threads(_handle);}
- (NSUInteger)threadExecutionWidth {return nmb_compute_pipeline_execution_width(_handle);}
@end
@interface NBRenderPipeline : NBObject {
 std::atomic<int8_t> _writes;   // metal52: 0 not asked yet, 1 no, 2 yes
}
@property(nonatomic) NmbRenderPipeline *handle;
- (bool)writesMemory;
@end
@implementation NBRenderPipeline
- (void)dealloc {nmb_render_pipeline_release(_handle);}
- (bool)writesMemory {
 int8_t w=_writes.load(std::memory_order_relaxed);
 if(!w){w=nmb_render_pipeline_writes_memory(_handle)?2:1;_writes.store(w,std::memory_order_relaxed);}
 return w==2;
}
// The threadgroup size a tile dispatch of this pipeline could use: the device's limit (no tile shaders are offered).
- (NSUInteger)maxTotalThreadsPerThreadgroup {
 uint64_t s[3]={};if(!nmb_device_max_threads_per_threadgroup(gDevice,s))return 0;
 return s[0];
}
@end
@interface NBSampler : NBObject
@property(nonatomic) NmbSampler *handle;
@property(nonatomic) NmbSamplerDescriptor descriptor;   // metal50: what made it, for a binding that replaces its LOD clamps
@end
@implementation NBSampler {
 NSMutableDictionary<NSNumber *,NBSampler *> *_clamped;
}
- (void)dealloc {nmb_sampler_release(_handle);}
// metal50: this sampler with a binding's lodMinClamp:lodMaxClamp:, made once a pair and kept (at most 64 pairs).
- (NBSampler *)withLodMin:(float)lodMin max:(float)lodMax {
 if(lodMin==_descriptor.lod_min && lodMax==_descriptor.lod_max)return self;
 uint32_t bits[2];memcpy(bits,&lodMin,4);memcpy(bits+1,&lodMax,4);
 NSNumber *key=@(((uint64_t)bits[0]<<32)|bits[1]);
 @synchronized(self) {
  if(!_clamped || _clamped.count>=64)_clamped=[NSMutableDictionary dictionary];
  if(NBSampler *found=_clamped[key])return found;
  NmbSamplerDescriptor d=_descriptor;d.lod_min=lodMin;d.lod_max=lodMax;
  NmbSampler *handle=nmb_sampler_new(gDevice,&d);
  if(!handle){NBLOG(@"native-metal: sampler with LOD clamps refused: %@",lastError());return nil;}
  NBSampler *sampler=[NBSampler new];sampler.handle=handle;sampler.descriptor=d;_clamped[key]=sampler;
  return sampler;
 }
}
- (NSUInteger)pixelFormat {return MTLPixelFormatInvalid;}   // SPI: a sampler built from a plain descriptor names no format
@end
@interface NBDepthStencil : NBObject
@property(nonatomic) NmbDepthStencil *handle;
@end
@implementation NBDepthStencil
- (void)dealloc {nmb_depth_stencil_release(_handle);}
@end

// ---- events and fences ----
@interface NBEvent : NBObject
@property(nonatomic) NmbEvent *handle;
@end
@implementation NBEvent
- (void)dealloc {nmb_event_release(_handle);}
@end
@interface NBSharedEvent : NBEvent
@end
static void notified(void *context,uint64_t value);
@implementation NBSharedEvent
- (uint64_t)signaledValue {return nmb_shared_event_value(self.handle);}
- (void)setSignaledValue:(uint64_t)value {nmb_shared_event_set_value(self.handle,value);}
- (BOOL)waitUntilSignaledValue:(uint64_t)value timeoutMS:(uint64_t)milliseconds {return nmb_shared_event_wait(self.handle,value,milliseconds);}
// The block runs on the listener's dispatch queue (Metal's contract); the bridge's listener thread only forwards it there.
- (void)notifyListener:(MTLSharedEventListener *)listener atValue:(uint64_t)value block:(MTLSharedEventNotificationBlock)block {
 if(!block)return;
 dispatch_queue_t queue=listener.dispatchQueue?:dispatch_get_global_queue(QOS_CLASS_DEFAULT,0);
 NSArray *job=@[self,queue,[block copy]];
 if(!nmb_shared_event_notify(self.handle,value,notified,(__bridge_retained void *)job)) {
  (void)(__bridge_transfer NSArray *)(__bridge void *)job;
  NBLOG(@"native-metal: notifyListener refused: %@",lastError());
 }
}
// A handle for another process needs a kernel-backed event this bridge does not have yet: refused, never a handle that could not work.
- (MTLSharedEventHandle *)newSharedEventHandle {
 if(gMissing)gMissing("NBSharedEvent","newSharedEventHandle (cross-process)");
 return nil;
}
@end
static void notified(void *context,uint64_t value) {
 NSArray *job=(__bridge_transfer NSArray *)context;
 id<MTLSharedEvent> event=job[0];MTLSharedEventNotificationBlock block=job[2];
 dispatch_async(job[1],^{block(event,value);});
}
@interface NBFence : NBObject
@property(nonatomic) NmbFence *handle;
@end
@implementation NBFence
- (void)dealloc {nmb_fence_release(_handle);}
@end

// ---- command buffers and encoders ----
@interface NBQueue : NBObject
@property(nonatomic) NmbQueue *handle;
@property(atomic,strong) dispatch_queue_t completionQueue;   // SPI: where command buffers' handlers run (nil: the runtime's thread)
@end
@interface NBCommandBuffer : NBObject {
@public
 EncodedWork encodedWork;   // the command buffer's single encoder thread, not global counter deltas
 uint64_t createdUs;
 NSMutableArray *shadowSources;   // metal10: surface-backed targets of the presented size drawn by this command buffer
 std::vector<uint32_t> shadowPairs;   // metal10: {src, shadow} surface ids to name to the kernel once committed
 bool displayFrame;   // metal11: drew into a surface of the presented size (paceFrame at commit)
 NSMutableSet *writtenSurfaces;   // metal14: surfaces the GPU may write in this command buffer (invalidated at completion)
 NSMutableDictionary *userDictionary;   // metal16: Metal SPI, the caller's own per-command-buffer values
 // metal50: the last objects put in resourceOwners, by their address. The set keeps each alive until the work is done, so an address
 // here is still that object's: a scene binds the same few buffers and textures at every draw, and each binding cost a set's lookup.
 const void *held[128];
 std::unordered_set<void *> written;   // metal52: the buffers (NBBuffer's known) this command buffer may write, told to the driver
}
@property(nonatomic) NmbCommandBuffer *handle;
@property(nonatomic,strong) NBQueue *queue;
@property(atomic,copy) NSString *encodeFailure;
@property(atomic) BOOL committed,failedLocally;
@property(nonatomic) uint64_t committedUs;
@property(nonatomic) uint32_t commitIndex;
@property(nonatomic,strong) NSMutableArray *scheduledHandlers,*completedHandlers;
@property(nonatomic,strong) NSMutableSet *surfaces;
// Runtime handles retain GPU storage, but only the Objective-C owner retains
// a no-copy deallocator, its memory owner and texture/heap ancestry.
@property(nonatomic,strong) NSMutableSet *resourceOwners;
@property(nonatomic,strong) dispatch_group_t handlers;
@property(nonatomic,strong) dispatch_group_t schedulingHandlers;
@property(nonatomic) BOOL schedulingDelivered;
- (void)refuse:(NSString *)what;
@end
static inline void own(NBCommandBuffer *commandBuffer,id object) {
 const void *address=(__bridge const void *)object;
 const void *&slot=commandBuffer->held[((uintptr_t)address>>4)&127];
 if(slot==address)return;
 [commandBuffer.resourceOwners addObject:object];slot=address;
}
// metal52: `buffer`, held already (own), may be written by this command buffer: from now on its indices are the GPU's to read
static inline void writes(NBCommandBuffer *commandBuffer,NBBuffer *buffer) {
 if(buffer && buffer->known && commandBuffer->written.insert(buffer->known).second)indexCalls().writes(buffer->known,true);
}
static void writesOver(NBCommandBuffer *commandBuffer) {
 for(void *known:commandBuffer->written)indexCalls().writes(known,false);
 commandBuffer->written.clear();
}
@interface NBEncoder : NBObject
@property(nonatomic) NmbEncoder *handle;
@property(nonatomic,strong) NBCommandBuffer *commandBuffer;
@end
static void waitForResource(id resource) {
 const uint64_t began=nowUs();
 NSArray *pending;@synchronized(gInFlight){pending=gInFlight.allObjects;}
 for(NBCommandBuffer *commandBuffer in pending) {
  int dependency=-1;
  if([resource isKindOfClass:[NBBuffer class]])dependency=nmb_command_buffer_uses_buffer(commandBuffer.handle,[(NBBuffer *)resource handle]);
  else if([resource isKindOfClass:[NBTexture class]])dependency=nmb_command_buffer_uses_texture(commandBuffer.handle,[(NBTexture *)resource handle]);
  gResourceChecks++;
  // An unknown result retains the old conservative wait. False means no matching storage
  // (or GPU work already completed), not a fabricated completion for a pending dependency.
  if(dependency!=0)[(id<MTLCommandBuffer>)commandBuffer waitUntilCompleted];else gResourceSkipped++;
 }
 gTimeResourceWait.add(began);
}
@interface NBRenderEncoder : NBEncoder {
@public
 uint64_t _cull,_winding,_fill;   // Metal's defaults (none, clockwise, fill) are 0
 __unsafe_unretained NBBuffer *_bound[2][31];   // metal52: what the stages have bound, held by the command buffer
 bool _writing;   // a pipeline whose functions write memory is or was set
}
@end
@implementation NBEncoder
- (void)dealloc {if(_handle)nmb_encoder_discard(_handle);}
- (bool)check:(bool)ok what:(const char *)what {
 if(!ok)[_commandBuffer refuse:[NSString stringWithFormat:@"%s: %@",what,lastError()]];
 return ok;
}
- (void)endEncoding {
 NmbEncoder *handle=_handle;_handle=nullptr;
 if(!handle){[_commandBuffer refuse:@"endEncoding twice"];return;}
 [self check:nmb_encoder_end(handle) what:"endEncoding"];
}
- (void)insertDebugSignpost:(NSString *)s {(void)s;}
- (void)pushDebugGroup:(NSString *)s {(void)s;}
- (void)popDebugGroup {}
// Stage 0 compute, 1 vertex, 2 fragment (the bridge's numbering).
- (void)buffer:(id<MTLBuffer>)buffer offset:(NSUInteger)offset index:(NSUInteger)index stage:(uint32_t)stage {
 if(buffer && ![(id)buffer isKindOfClass:[NBBuffer class]]){[_commandBuffer refuse:@"foreign buffer"];return;}
 if(buffer)own(_commandBuffer,buffer);
 if(stage==0)writes(_commandBuffer,(NBBuffer *)buffer);   // metal52: a kernel's buffers do not say which it writes
 else if(stage<=2 && index<31) {
  NBRenderEncoder *render=(NBRenderEncoder *)self;render->_bound[stage-1][index]=(NBBuffer *)buffer;
  if(render->_writing)writes(_commandBuffer,(NBBuffer *)buffer);
 }
 [self check:nmb_encoder_set_buffer(_handle,stage,buffer?[(NBBuffer *)buffer handle]:nullptr,offset,(uint32_t)index) what:"setBuffer"];
}
- (void)texture:(id<MTLTexture>)texture index:(NSUInteger)index stage:(uint32_t)stage {
 if(texture && ![(id)texture isKindOfClass:[NBTexture class]]){[_commandBuffer refuse:@"foreign texture"];return;}
 if(texture)own(_commandBuffer,texture);
 if(texture && [(NBTexture *)texture surface]) {
  [_commandBuffer.surfaces addObject:texture];
  if(stage==0 || (texture.usage&MTLTextureUsageShaderWrite))[_commandBuffer->writtenSurfaces addObject:texture];   // metal14
 }
 [self check:nmb_encoder_set_texture(_handle,stage,texture?[(NBTexture *)texture handle]:nullptr,(uint32_t)index) what:"setTexture"];
}
- (void)sampler:(id<MTLSamplerState>)sampler index:(NSUInteger)index stage:(uint32_t)stage {
 if(sampler && ![(id)sampler isKindOfClass:[NBSampler class]]){[_commandBuffer refuse:@"foreign sampler"];return;}
 [self check:nmb_encoder_set_sampler(_handle,stage,sampler?[(NBSampler *)sampler handle]:nullptr,(uint32_t)index) what:"setSamplerState"];
}
- (void)sampler:(id<MTLSamplerState>)sampler lodMin:(float)lodMin max:(float)lodMax index:(NSUInteger)index stage:(uint32_t)stage {
 if(sampler && ![(id)sampler isKindOfClass:[NBSampler class]]){[_commandBuffer refuse:@"foreign sampler"];return;}
 NBSampler *clamped=sampler?[(NBSampler *)sampler withLodMin:lodMin max:lodMax]:nil;
 if(sampler && !clamped)clamped=(NBSampler *)sampler;
 [self sampler:(id<MTLSamplerState>)clamped index:index stage:stage];
}
- (void)bytes:(const void *)bytes length:(NSUInteger)length index:(NSUInteger)index stage:(uint32_t)stage {
 [self check:nmb_encoder_set_bytes(_handle,stage,bytes,length,(uint32_t)index) what:"setBytes"];
}
- (void)fence:(id<MTLFence>)fence stages:(uint64_t)stages update:(bool)update {
 if(![(id)fence isKindOfClass:[NBFence class]]){[_commandBuffer refuse:@"foreign fence"];return;}
 NmbFence *handle=[(NBFence *)fence handle];
 [self check:update?nmb_encoder_update_fence(_handle,handle,stages):nmb_encoder_wait_fence(_handle,handle,stages) what:update?"updateFence":"waitForFence"];
}
- (void)updateFence:(id<MTLFence>)fence {[self fence:fence stages:0 update:true];}
- (void)waitForFence:(id<MTLFence>)fence {[self fence:fence stages:0 update:false];}
- (void)offset:(NSUInteger)offset index:(NSUInteger)index stage:(uint32_t)stage {
 [self check:nmb_encoder_set_buffer_offset(_handle,stage,offset,(uint32_t)index) what:"setBufferOffset"];
}
@end

@interface NBComputeEncoder : NBEncoder
@property(nonatomic) MTLDispatchType dispatchType;   // as asked for; a concurrent encoder's dispatches run in order all the same
@end
@implementation NBComputeEncoder
- (void)setComputePipelineState:(id<MTLComputePipelineState>)state {
 if(![(id)state isKindOfClass:[NBComputePipeline class]]){[self.commandBuffer refuse:@"foreign compute pipeline"];return;}
 [self check:nmb_compute_set_pipeline(self.handle,[(NBComputePipeline *)state handle]) what:"setComputePipelineState"];
}
- (void)setBuffer:(id<MTLBuffer>)b offset:(NSUInteger)o atIndex:(NSUInteger)i {[self buffer:b offset:o index:i stage:0];}
- (void)setBufferOffset:(NSUInteger)o atIndex:(NSUInteger)i {[self offset:o index:i stage:0];}
- (void)setBuffers:(const id<MTLBuffer> __unsafe_unretained [])b offsets:(const NSUInteger [])o withRange:(NSRange)r {
 for(NSUInteger k=0;k<r.length;k++)[self buffer:b[k] offset:o[k] index:r.location+k stage:0];
}
- (void)setBytes:(const void *)p length:(NSUInteger)n atIndex:(NSUInteger)i {[self bytes:p length:n index:i stage:0];}
- (void)setTexture:(id<MTLTexture>)t atIndex:(NSUInteger)i {[self texture:t index:i stage:0];}
- (void)setTextures:(const id<MTLTexture> __unsafe_unretained [])t withRange:(NSRange)r {
 for(NSUInteger k=0;k<r.length;k++)[self texture:t[k] index:r.location+k stage:0];
}
- (void)setSamplerState:(id<MTLSamplerState>)s atIndex:(NSUInteger)i {[self sampler:s index:i stage:0];}
- (void)setThreadgroupMemoryLength:(NSUInteger)n atIndex:(NSUInteger)i {
 [self check:nmb_compute_set_threadgroup_memory(self.handle,(uint32_t)n,(uint32_t)i) what:"setThreadgroupMemoryLength"];
}
- (void)dispatch:(MTLSize)size group:(MTLSize)group threads:(bool)threads {
 gDispatches++;self.commandBuffer->encodedWork.dispatches++;
 const uint64_t s[3]={size.width,size.height,size.depth},g[3]={group.width,group.height,group.depth};
 [self check:nmb_compute_dispatch(self.handle,s,g,threads) what:"dispatch"];
}
- (void)dispatchThreads:(MTLSize)t threadsPerThreadgroup:(MTLSize)g {[self dispatch:t group:g threads:true];}
- (void)dispatchThreadgroups:(MTLSize)t threadsPerThreadgroup:(MTLSize)g {[self dispatch:t group:g threads:false];}
- (void)memoryBarrierWithScope:(MTLBarrierScope)s {(void)s;}
@end

@implementation NBRenderEncoder
- (void)setRenderPipelineState:(id<MTLRenderPipelineState>)state {
 if(![(id)state isKindOfClass:[NBRenderPipeline class]]){[self.commandBuffer refuse:@"foreign render pipeline"];return;}
 [self check:nmb_render_set_pipeline(self.handle,[(NBRenderPipeline *)state handle]) what:"setRenderPipelineState"];
 if(!_writing && [(NBRenderPipeline *)state writesMemory]) {
  _writing=true;
  for(auto &stage:_bound)for(NBBuffer *buffer:stage)writes(self.commandBuffer,buffer);
 }
}
- (void)setVertexBuffer:(id<MTLBuffer>)b offset:(NSUInteger)o atIndex:(NSUInteger)i {[self buffer:b offset:o index:i stage:1];}
- (void)setFragmentBuffer:(id<MTLBuffer>)b offset:(NSUInteger)o atIndex:(NSUInteger)i {[self buffer:b offset:o index:i stage:2];}
- (void)setVertexBufferOffset:(NSUInteger)o atIndex:(NSUInteger)i {[self offset:o index:i stage:1];}
- (void)setFragmentBufferOffset:(NSUInteger)o atIndex:(NSUInteger)i {[self offset:o index:i stage:2];}
- (void)setVertexBuffers:(const id<MTLBuffer> __unsafe_unretained [])b offsets:(const NSUInteger [])o withRange:(NSRange)r {
 for(NSUInteger k=0;k<r.length;k++)[self buffer:b[k] offset:o[k] index:r.location+k stage:1];
}
- (void)setFragmentBuffers:(const id<MTLBuffer> __unsafe_unretained [])b offsets:(const NSUInteger [])o withRange:(NSRange)r {
 for(NSUInteger k=0;k<r.length;k++)[self buffer:b[k] offset:o[k] index:r.location+k stage:2];
}
- (void)setVertexBytes:(const void *)p length:(NSUInteger)n atIndex:(NSUInteger)i {[self bytes:p length:n index:i stage:1];}
- (void)setFragmentBytes:(const void *)p length:(NSUInteger)n atIndex:(NSUInteger)i {[self bytes:p length:n index:i stage:2];}
- (void)setVertexTexture:(id<MTLTexture>)t atIndex:(NSUInteger)i {[self texture:t index:i stage:1];}
- (void)setFragmentTexture:(id<MTLTexture>)t atIndex:(NSUInteger)i {[self texture:t index:i stage:2];}
- (void)setFragmentTextures:(const id<MTLTexture> __unsafe_unretained [])t withRange:(NSRange)r {
 for(NSUInteger k=0;k<r.length;k++)[self texture:t[k] index:r.location+k stage:2];
}
- (void)setVertexSamplerState:(id<MTLSamplerState>)s atIndex:(NSUInteger)i {[self sampler:s index:i stage:1];}
- (void)setFragmentSamplerState:(id<MTLSamplerState>)s atIndex:(NSUInteger)i {[self sampler:s index:i stage:2];}
- (void)setDepthStencilState:(id<MTLDepthStencilState>)state {
 if(state && ![(id)state isKindOfClass:[NBDepthStencil class]]){[self.commandBuffer refuse:@"foreign depth/stencil state"];return;}
 [self check:nmb_render_set_depth_stencil(self.handle,state?[(NBDepthStencil *)state handle]:nullptr) what:"setDepthStencilState"];
}
- (void)setViewport:(MTLViewport)v {
 const double values[6]={v.originX,v.originY,v.width,v.height,v.znear,v.zfar};
 [self check:nmb_render_set_viewport(self.handle,values) what:"setViewport"];
}
- (void)setScissorRect:(MTLScissorRect)r {
 const uint64_t values[4]={r.x,r.y,r.width,r.height};
 [self check:nmb_render_set_scissor(self.handle,values) what:"setScissorRect"];
}
// The runtime takes cull mode, winding and fill mode together; this encoder keeps Metal's defaults until each is set.
- (void)raster {[self check:nmb_render_set_raster(self.handle,_cull,_winding,_fill) what:"raster state"];}
- (void)setCullMode:(MTLCullMode)m {if(_cull!=(uint64_t)m){_cull=(uint64_t)m;[self raster];}}
- (void)setFrontFacingWinding:(MTLWinding)w {if(_winding!=(uint64_t)w){_winding=(uint64_t)w;[self raster];}}
- (void)setTriangleFillMode:(MTLTriangleFillMode)f {if(_fill!=(uint64_t)f){_fill=(uint64_t)f;[self raster];}}
- (void)setDepthBias:(float)bias slopeScale:(float)slope clamp:(float)clamp {
 [self check:nmb_render_set_depth_bias(self.handle,bias,slope,clamp) what:"setDepthBias"];
}
- (void)setLineWidth:(float)width {[self check:nmb_render_set_line_width(self.handle,width) what:"setLineWidth"];}
- (void)setVisibilityResultMode:(MTLVisibilityResultMode)mode offset:(NSUInteger)offset {
 [self check:nmb_render_set_visibility_mode(self.handle,mode,offset) what:"setVisibilityResultMode"];
}
- (void)setFragmentTexture:(id<MTLTexture>)t atTextureIndex:(NSUInteger)ti samplerState:(id<MTLSamplerState>)s atSamplerIndex:(NSUInteger)si {
 [self texture:t index:ti stage:2];[self sampler:s index:si stage:2];
}
// Tile shaders and imageblock tile memory (Apple GPU families 4 and up) are not offered: supportsTileShaders answers no, and a call that
// reaches one anyway fails its command buffer.
- (NSUInteger)tileWidth {return 0;}
- (NSUInteger)tileHeight {return 0;}
- (void)setTileTexture:(id<MTLTexture>)t atIndex:(NSUInteger)i {(void)t;(void)i;[self.commandBuffer refuse:@"tile shaders are not supported"];}
- (void)setTileBytes:(const void *)p length:(NSUInteger)n atIndex:(NSUInteger)i {(void)p;(void)n;(void)i;[self.commandBuffer refuse:@"tile shaders are not supported"];}
- (void)dispatchThreadsPerTile:(MTLSize)size {(void)size;[self.commandBuffer refuse:@"tile shaders are not supported"];}
- (void)dispatchThreadsPerTile:(MTLSize)size inRegion:(MTLRegion)region {(void)size;(void)region;[self.commandBuffer refuse:@"tile shaders are not supported"];}
- (void)setStencilReferenceValue:(uint32_t)v {[self check:nmb_render_set_stencil_reference(self.handle,v,v) what:"setStencilReferenceValue"];}
- (void)setStencilFrontReferenceValue:(uint32_t)f backReferenceValue:(uint32_t)b {
 [self check:nmb_render_set_stencil_reference(self.handle,f,b) what:"setStencilReferenceValues"];
}
- (void)setBlendColorRed:(float)r green:(float)g blue:(float)b alpha:(float)a {
 const float c[4]={r,g,b,a};[self check:nmb_render_set_blend_color(self.handle,c) what:"setBlendColor"];
}
- (void)drawPrimitives:(MTLPrimitiveType)t vertexStart:(NSUInteger)s vertexCount:(NSUInteger)n instanceCount:(NSUInteger)i baseInstance:(NSUInteger)b {
 gDraws++;self.commandBuffer->encodedWork.draws++;
 [self check:nmb_render_draw(self.handle,t,(uint32_t)s,(uint32_t)n,(uint32_t)i,(uint32_t)b) what:"drawPrimitives"];
}
- (void)drawPrimitives:(MTLPrimitiveType)t vertexStart:(NSUInteger)s vertexCount:(NSUInteger)n instanceCount:(NSUInteger)i {
 [self drawPrimitives:t vertexStart:s vertexCount:n instanceCount:i baseInstance:0];
}
- (void)drawPrimitives:(MTLPrimitiveType)t vertexStart:(NSUInteger)s vertexCount:(NSUInteger)n {
 [self drawPrimitives:t vertexStart:s vertexCount:n instanceCount:1 baseInstance:0];
}
- (void)drawIndexedPrimitives:(MTLPrimitiveType)t indexCount:(NSUInteger)n indexType:(MTLIndexType)k indexBuffer:(id<MTLBuffer>)b indexBufferOffset:(NSUInteger)o
                instanceCount:(NSUInteger)i baseVertex:(NSInteger)v baseInstance:(NSUInteger)bi {
 if(![(id)b isKindOfClass:[NBBuffer class]]){[self.commandBuffer refuse:@"foreign index buffer"];return;}
 own(self.commandBuffer,b);
 gDraws++;self.commandBuffer->encodedWork.draws++;
 [self check:nmb_render_draw_indexed(self.handle,t,(uint32_t)n,k,[(NBBuffer *)b handle],o,(uint32_t)i,(int32_t)v,(uint32_t)bi) what:"drawIndexedPrimitives"];
}
- (void)drawIndexedPrimitives:(MTLPrimitiveType)t indexCount:(NSUInteger)n indexType:(MTLIndexType)k indexBuffer:(id<MTLBuffer>)b indexBufferOffset:(NSUInteger)o
                instanceCount:(NSUInteger)i {
 [self drawIndexedPrimitives:t indexCount:n indexType:k indexBuffer:b indexBufferOffset:o instanceCount:i baseVertex:0 baseInstance:0];
}
- (void)drawIndexedPrimitives:(MTLPrimitiveType)t indexCount:(NSUInteger)n indexType:(MTLIndexType)k indexBuffer:(id<MTLBuffer>)b indexBufferOffset:(NSUInteger)o {
 [self drawIndexedPrimitives:t indexCount:n indexType:k indexBuffer:b indexBufferOffset:o instanceCount:1 baseVertex:0 baseInstance:0];
}
- (void)updateFence:(id<MTLFence>)fence afterStages:(MTLRenderStages)stages {[self fence:fence stages:stages update:true];}
- (void)waitForFence:(id<MTLFence>)fence beforeStages:(MTLRenderStages)stages {[self fence:fence stages:stages update:false];}
@end

@interface NBBlitEncoder : NBEncoder
@end
// The slices a blit counts: an array's layers, six of them a cube.
static NSUInteger sliceCount(id<MTLTexture> t) {
 return t.arrayLength*(t.textureType==MTLTextureTypeCube || t.textureType==MTLTextureTypeCubeArray?6:1);
}
@implementation NBBlitEncoder
// The arguments are passed as a plain array: an NSArray literal raises on a nil element, and a nil resource (a refused allocation) must fail the
// command buffer like any invalid argument, not abort the host process.
#define NB_OBJECTS(...) ((__unsafe_unretained id[]){__VA_ARGS__})
- (bool)buffers:(__unsafe_unretained id *)objects count:(size_t)count {
 for(size_t i=0;i<count;i++)if(![objects[i] isKindOfClass:[NBBuffer class]]){[self.commandBuffer refuse:@"missing or foreign blit buffer"];return false;}
 for(size_t i=0;i<count;i++)own(self.commandBuffer,objects[i]);
 return true;
}
- (bool)textures:(__unsafe_unretained id *)objects count:(size_t)count {
 for(size_t i=0;i<count;i++) {
  id o=objects[i];
  if(![o isKindOfClass:[NBTexture class]]){[self.commandBuffer refuse:@"missing or foreign blit texture"];return false;}
  own(self.commandBuffer,o);
  if([(NBTexture *)o surface]){[self.commandBuffer.surfaces addObject:o];[self.commandBuffer->writtenSurfaces addObject:o];}   // metal14: either end
 }
 return true;
}
- (void)copyFromBuffer:(id<MTLBuffer>)s sourceOffset:(NSUInteger)so toBuffer:(id<MTLBuffer>)d destinationOffset:(NSUInteger)dO size:(NSUInteger)n {
 if(![self buffers:NB_OBJECTS(s,d) count:2])return;
 writes(self.commandBuffer,(NBBuffer *)d);
 [self check:nmb_blit_copy_buffer(self.handle,[(NBBuffer *)s handle],so,[(NBBuffer *)d handle],dO,n) what:"copyFromBuffer:toBuffer:"];
}
- (void)fillBuffer:(id<MTLBuffer>)b range:(NSRange)r value:(uint8_t)v {
 if(![self buffers:NB_OBJECTS(b) count:1])return;
 writes(self.commandBuffer,(NBBuffer *)b);
 [self check:nmb_blit_fill_buffer(self.handle,[(NBBuffer *)b handle],r.location,r.location+r.length,v) what:"fillBuffer"];
}
- (void)copyFromTexture:(id<MTLTexture>)s sourceSlice:(NSUInteger)ss sourceLevel:(NSUInteger)sl sourceOrigin:(MTLOrigin)so sourceSize:(MTLSize)z
              toTexture:(id<MTLTexture>)d destinationSlice:(NSUInteger)ds destinationLevel:(NSUInteger)dl destinationOrigin:(MTLOrigin)dO {
 if(![self textures:NB_OBJECTS(s,d) count:2])return;
 const uint64_t a[3]={so.x,so.y,so.z},size[3]={z.width,z.height,z.depth},b[3]={dO.x,dO.y,dO.z};
 [self check:nmb_blit_copy_texture(self.handle,[(NBTexture *)s handle],ss,sl,a,size,[(NBTexture *)d handle],ds,dl,b) what:"copyFromTexture:toTexture:"];
}
- (void)copyFromTexture:(id<MTLTexture>)s toTexture:(id<MTLTexture>)d {
 if(![self textures:NB_OBJECTS(s,d) count:2])return;
 const NSUInteger levels=MIN(s.mipmapLevelCount,d.mipmapLevelCount),slices=MIN(sliceCount(s),sliceCount(d));   // metal50: a cube's six
 for(NSUInteger slice=0;slice<slices;slice++)for(NSUInteger level=0;level<levels;level++) {
  MTLSize size=MTLSizeMake(MAX(s.width>>level,(NSUInteger)1),MAX(s.height>>level,(NSUInteger)1),MAX(s.depth>>level,(NSUInteger)1));
  [self copyFromTexture:s sourceSlice:slice sourceLevel:level sourceOrigin:MTLOriginMake(0,0,0) sourceSize:size toTexture:d destinationSlice:slice
       destinationLevel:level destinationOrigin:MTLOriginMake(0,0,0)];
 }
}
- (void)copyFromBuffer:(id<MTLBuffer>)s sourceOffset:(NSUInteger)o sourceBytesPerRow:(NSUInteger)row sourceBytesPerImage:(NSUInteger)image
            sourceSize:(MTLSize)z toTexture:(id<MTLTexture>)d destinationSlice:(NSUInteger)slice destinationLevel:(NSUInteger)level
     destinationOrigin:(MTLOrigin)dO {
 [self copyFromBuffer:s sourceOffset:o sourceBytesPerRow:row sourceBytesPerImage:image sourceSize:z toTexture:d destinationSlice:slice
     destinationLevel:level destinationOrigin:dO options:MTLBlitOptionNone];
}
- (void)copyFromBuffer:(id<MTLBuffer>)s sourceOffset:(NSUInteger)o sourceBytesPerRow:(NSUInteger)row sourceBytesPerImage:(NSUInteger)image
            sourceSize:(MTLSize)z toTexture:(id<MTLTexture>)d destinationSlice:(NSUInteger)slice destinationLevel:(NSUInteger)level
     destinationOrigin:(MTLOrigin)dO options:(MTLBlitOption)option {
 if(![self buffers:NB_OBJECTS(s) count:1] || ![self textures:NB_OBJECTS(d) count:1])return;
 const uint64_t size[3]={z.width,z.height,z.depth},b[3]={dO.x,dO.y,dO.z};
 [self check:nmb_blit_buffer_to_texture(self.handle,[(NBBuffer *)s handle],o,row,image,size,[(NBTexture *)d handle],slice,level,b,(uint64_t)option) what:"copyFromBuffer:toTexture:"];
}
- (void)copyFromTexture:(id<MTLTexture>)s sourceSlice:(NSUInteger)slice sourceLevel:(NSUInteger)level sourceOrigin:(MTLOrigin)so sourceSize:(MTLSize)z
               toBuffer:(id<MTLBuffer>)d destinationOffset:(NSUInteger)o destinationBytesPerRow:(NSUInteger)row destinationBytesPerImage:(NSUInteger)image {
 [self copyFromTexture:s sourceSlice:slice sourceLevel:level sourceOrigin:so sourceSize:z toBuffer:d destinationOffset:o destinationBytesPerRow:row
     destinationBytesPerImage:image options:MTLBlitOptionNone];
}
- (void)copyFromTexture:(id<MTLTexture>)s sourceSlice:(NSUInteger)slice sourceLevel:(NSUInteger)level sourceOrigin:(MTLOrigin)so sourceSize:(MTLSize)z
               toBuffer:(id<MTLBuffer>)d destinationOffset:(NSUInteger)o destinationBytesPerRow:(NSUInteger)row destinationBytesPerImage:(NSUInteger)image
                options:(MTLBlitOption)option {
 if(![self textures:NB_OBJECTS(s) count:1] || ![self buffers:NB_OBJECTS(d) count:1])return;
 writes(self.commandBuffer,(NBBuffer *)d);
 const uint64_t a[3]={so.x,so.y,so.z},size[3]={z.width,z.height,z.depth};
 [self check:nmb_blit_texture_to_buffer(self.handle,[(NBTexture *)s handle],slice,level,a,size,[(NBBuffer *)d handle],o,row,image,(uint64_t)option) what:"copyFromTexture:toBuffer:"];
}
- (void)generateMipmapsForTexture:(id<MTLTexture>)t {
 if(![self textures:NB_OBJECTS(t) count:1])return;
 [self check:nmb_blit_generate_mipmaps(self.handle,[(NBTexture *)t handle]) what:"generateMipmapsForTexture"];
}
- (void)synchronizeResource:(id<MTLResource>)r {(void)r;}
@end

static void completed(void *context);
static void scheduled(void *context);
/*
 * metal10 (2026-12-04): GPU-scaled panel frames for Metal (kernel 0156, as eagl.c's shadow_draw did for OpenGL).
 * fetchult56: the display's presenter took 13.4 ms of CPU a frame to scale every 828x1792 frame down to the 720x1604
 * panel ("GPU-scaled 0, scaled here 117"), on top of waiting ~13 ms for the GPU and ~7.5 ms for the scan: ~34 ms a frame.
 * With OpenGL the GPU drew a panel-sized copy (the shadow) and the kernel copied it one to one in ~1.4 ms. Here a command
 * buffer that drew into a surface the display swaps (the kernel's sysctl sweetmali.fbshadow names the last four, and the
 * sizes) gets one more pass at its end, before it is committed: the frame sampled with a linear filter into a panel-sized
 * surface of ours, so it goes to the GPU in the same submission as the frame itself. Two shadows a surface, drawn into in
 * turn (fix14: the kernel may still be copying the other). After the commit the pair is named to the kernel. The shader
 * (shadow.metal) is in this binary's __DATA,__sweetshadow section. Off: /var/sweet/noshadow, env SWEET_NO_SHADOW (abtest
 * token "noshadow"), boot-arg sweetfbshadow=0 (the kernel then answers no sizes).
 */
namespace {
struct ShadowEntry {uint32_t src=0;IOSurfaceRef surface[2]={};id<MTLTexture> texture[2]={nil,nil};unsigned next=0;uint64_t usedUs=0;};
std::mutex gShadowLock;
int gShadowOn=-1;
uint32_t gShadowInfo[8];          // panel w, h, presented w, h, the last four surfaces swapped (the kernel's)
uint64_t gShadowInfoUs;
id<MTLRenderPipelineState> gShadowPipeline[2];   // [0] BGRA8Unorm, [1] BGRA8Unorm_sRGB
id<MTLSamplerState> gShadowSampler;
ShadowEntry gShadowEntries[4];
std::atomic<uint64_t> gShadowsDrawn{0},gShadowsMade{0};
}
static void shadowSay(NSString *text) {sm2_logs(text.UTF8String);}
// With gShadowLock held: the kernel's sizes and last swapped surfaces, read again every 50 ms. False: no answer.
static bool shadowInfo() {
 const uint64_t now=nowUs();
 if(now-gShadowInfoUs>50000) {
  size_t size=sizeof(gShadowInfo);
  if(sysctlbyname("sweetmali.fbshadow",gShadowInfo,&size,nullptr,0)!=0 || size<sizeof(gShadowInfo))gShadowInfo[0]=0;
  gShadowInfoUs=now;
 }
 return gShadowInfo[0]!=0 && gShadowInfo[2]!=0;
}
/*
 * metal11 (2026-12-04): how fast frames come while something moves. fetchult57: GPU-scaled frames cut the display's copy
 * from 13.4 to 1.5 ms, yet the frames shown in each 10 s of the scripted touches stayed ~100: those windows mix animation
 * with still moments, so they cannot tell. Here every committed command buffer that drew into a surface of the presented
 * size is a frame; the time since the previous one is counted in bands, and every 10 s one line: frames, the bands, and
 * the frame rate while animating (frames no more than 50 ms apart, over the time they span).
 */
namespace {
std::mutex gPaceLock;
uint64_t gPaceLastUs,gPaceWindowUs,gPaceBands[7],gPaceAnimatedUs,gPaceAnimated,gPaceFrames;
/*
 * metal17 (fps, fetchult66): where a display frame's time goes, on the CPU side. Per frame (a command buffer that drew
 * into a surface of the presented size): from the command buffer's creation to its commit (CoreAnimation encoding the
 * frame, with what it does in between), the time inside commit (this driver: shadows, cache cleaning, the submission),
 * the committing thread's CPU since its previous frame (CoreAnimation and this driver together), and from commit to
 * completion (the GPU, the queue before it and the callback). Medians and 90th percentiles every 10 s with the pace line.
 */
struct FrameSamples {
 uint32_t v[512];unsigned n=0;
 void add(uint64_t x){if(n<512)v[n++]=(uint32_t)std::min<uint64_t>(x,0xffffffffu);}
 double ms(double f){if(!n)return 0;std::sort(v,v+n);return v[std::min<unsigned>(n-1,(unsigned)(f*n))]/1000.0;}
};
FrameSamples gFrameAge,gFrameCommit,gFrameCpu,gFrameDone;
uint64_t gFrameCpuLast;mach_port_t gFrameCpuThread;
}
static uint64_t threadCpuUs() {
 thread_basic_info_data_t t{};mach_msg_type_number_t n=THREAD_BASIC_INFO_COUNT;mach_port_t self=mach_thread_self();uint64_t us=0;
 if(thread_info(self,THREAD_BASIC_INFO,(thread_info_t)&t,&n)==KERN_SUCCESS)
  us=(uint64_t)(t.user_time.seconds+t.system_time.seconds)*1000000+t.user_time.microseconds+t.system_time.microseconds;
 mach_port_deallocate(mach_task_self(),self);
 return us;
}
// metal17: a display frame's commit to completion (the runtime's completion callback)
static void frameDone(uint64_t us) {std::lock_guard<std::mutex> lock(gPaceLock);gFrameDone.add(us);}
static void paceFrame(uint64_t ageUs,uint64_t commitUs) {
 const uint64_t cpu=threadCpuUs();mach_port_t me=pthread_mach_thread_np(pthread_self());
 std::lock_guard<std::mutex> lock(gPaceLock);
 const uint64_t now=nowUs();
 gFrameAge.add(ageUs);gFrameCommit.add(commitUs);
 if(gFrameCpuThread==me && gFrameCpuLast && cpu>=gFrameCpuLast && now-gPaceLastUs<200000)gFrameCpu.add(cpu-gFrameCpuLast);
 gFrameCpuThread=me;gFrameCpuLast=cpu;
 if(!gPaceWindowUs)gPaceWindowUs=now;
 if(gPaceLastUs) {
  const uint64_t gap=now-gPaceLastUs;
  // metal13: one band more, and "moving" = up to 200 ms apart (metal11's 50 ms left the stutters out of the figure)
  const int band=gap<=17500?0:gap<=34000?1:gap<=50000?2:gap<=67000?3:gap<=100000?4:gap<=200000?5:6;
  gPaceBands[band]++;
  if(band<6){gPaceAnimated++;gPaceAnimatedUs+=gap;}
 }
 gPaceLastUs=now;gPaceFrames++;
 if(now-gPaceWindowUs>=10000000) {
  char line[300];
  snprintf(line,sizeof line,"native-metal: pace (metal13): %llu frames in %llu ms; apart <=17 ms %llu, <=34 %llu, <=50 %llu, <=67 %llu, <=100 %llu, <=200 %llu, idle %llu; moving %.1f fps (%llu frames over %llu ms)",
           gPaceFrames,(now-gPaceWindowUs)/1000,gPaceBands[0],gPaceBands[1],gPaceBands[2],gPaceBands[3],gPaceBands[4],gPaceBands[5],gPaceBands[6],
           gPaceAnimatedUs?gPaceAnimated*1e6/(double)gPaceAnimatedUs:0.0,gPaceAnimated,gPaceAnimatedUs/1000);
  sm2_logs(line);
  snprintf(line,sizeof line,"metal17 frames: %u: encode %.1f/%.1f ms, in commit %.1f/%.1f, committing thread's CPU %.1f/%.1f (%u frames in a row), commit to done %.1f/%.1f (median/90th)",
           gFrameAge.n,gFrameAge.ms(0.5),gFrameAge.ms(0.9),gFrameCommit.ms(0.5),gFrameCommit.ms(0.9),gFrameCpu.ms(0.5),gFrameCpu.ms(0.9),gFrameCpu.n,
           gFrameDone.ms(0.5),gFrameDone.ms(0.9));
  sm2_logs(line);
  gFrameAge.n=gFrameCommit.n=gFrameCpu.n=gFrameDone.n=0;
  gPaceWindowUs=now;gPaceFrames=0;gPaceAnimated=0;gPaceAnimatedUs=0;for(auto &b:gPaceBands)b=0;
 }
}
// metal14: whether the display cleans and invalidates what it shows itself (kernel 0180, sysctl sweetmali.fbcaps bit 0), once.
static bool displayCleansItself() {
 static int caps=-1;
 if(caps<0) {
  unsigned v=0;size_t n=sizeof v;
  caps=(sysctlbyname("sweetmali.fbcaps",&v,&n,nullptr,0)==0 && n==sizeof v)?(int)v:0;
  if(access("/var/sweet/flushall",F_OK)==0)caps=0;
  char line[96];snprintf(line,sizeof line,"metal14: the display %s what it shows (fbcaps %d)",(caps&1)?"cleans":"does not clean",caps);
  sm2_logs(line);
 }
 return (caps&1)!=0;
}
// metal14: the surfaces the display reads -- the kernel's last four swapped and the shadows drawn here -- and the sizes {panel w, h,
// presented w, h}; 0 where the display does not clean them itself (flushSurfaces then does, as before).
static unsigned displaySurfaceIds(uint32_t *ids,unsigned max,uint32_t sizes[4]) {
 if(!displayCleansItself())return 0;
 std::lock_guard<std::mutex> lock(gShadowLock);
 if(!shadowInfo())return 0;
 unsigned n=0;
 for(int i=0;i<4;i++)sizes[i]=gShadowInfo[i];
 for(int i=4;i<8 && n<max;i++)if(gShadowInfo[i])ids[n++]=gShadowInfo[i];
 for(ShadowEntry &e:gShadowEntries)for(int k=0;k<2 && n<max;k++)if(e.surface[k])ids[n++]=IOSurfaceGetID(e.surface[k]);
 return n;
}
// With gShadowLock held. False: no shadows (off, no kernel answer, no pipeline).
static bool shadowReady() {
 if(gShadowOn<0) {
  gShadowOn=getenv("SWEET_NO_SHADOW")==nullptr && access("/var/sweet/noshadow",F_OK)!=0;
  if(gShadowOn) {
   Dl_info info={};unsigned long size=0;const uint8_t *bytes=nullptr;
   if(dladdr((const void *)&shadowReady,&info) && info.dli_fbase)
    bytes=getsectiondata((const struct mach_header_64 *)info.dli_fbase,"__DATA","__sweetshadow",&size);
   NSError *error=nil;id<MTLLibrary> library=nil;
   if(bytes && size) {
    dispatch_data_t data=dispatch_data_create(bytes,size,nullptr,DISPATCH_DATA_DESTRUCTOR_DEFAULT);
    library=[(id<MTLDevice>)gDeviceObject newLibraryWithData:data error:&error];
   }
   id<MTLFunction> v=[library newFunctionWithName:@"sweet_shadow_vertex"],f=[library newFunctionWithName:@"sweet_shadow_fragment"];
   MTLSamplerDescriptor *sd=[MTLSamplerDescriptor new];
   sd.minFilter=MTLSamplerMinMagFilterLinear;sd.magFilter=MTLSamplerMinMagFilterLinear;
   sd.sAddressMode=MTLSamplerAddressModeClampToEdge;sd.tAddressMode=MTLSamplerAddressModeClampToEdge;
   gShadowSampler=v&&f?[(id<MTLDevice>)gDeviceObject newSamplerStateWithDescriptor:sd]:nil;
   const MTLPixelFormat formats[2]={MTLPixelFormatBGRA8Unorm,MTLPixelFormatBGRA8Unorm_sRGB};
   for(int i=0;i<2 && gShadowSampler;i++) {
    MTLRenderPipelineDescriptor *pd=[MTLRenderPipelineDescriptor new];
    pd.vertexFunction=v;pd.fragmentFunction=f;pd.colorAttachments[0].pixelFormat=formats[i];
    gShadowPipeline[i]=[(id<MTLDevice>)gDeviceObject newRenderPipelineStateWithDescriptor:pd error:&error];
   }
   gShadowOn=gShadowPipeline[0]!=nil && gShadowPipeline[1]!=nil;
   shadowSay([NSString stringWithFormat:@"native-metal: GPU-scaled panel frames (metal10): %s (shader %lu bytes%s%@)",
              gShadowOn?"on":"OFF",size,error?": ":"",error?error.localizedDescription:@""]);
  } else shadowSay(@"native-metal: GPU-scaled panel frames (metal10): off (noshadow)");
 }
 if(!gShadowOn)return false;
 return shadowInfo();
}
static IOSurfaceRef shadowSurface(uint32_t width,uint32_t height) {
 int32_t w=(int32_t)width,h=(int32_t)height,bpe=4,row=(int32_t)width*4,format=0x42475241;   // 'BGRA'
 NSDictionary *properties=@{(__bridge NSString *)kIOSurfaceWidth:@(w),(__bridge NSString *)kIOSurfaceHeight:@(h),
                            (__bridge NSString *)kIOSurfaceBytesPerElement:@(bpe),(__bridge NSString *)kIOSurfaceBytesPerRow:@(row),
                            (__bridge NSString *)kIOSurfacePixelFormat:@(format)};
 return IOSurfaceCreate((__bridge CFDictionaryRef)properties);
}
// Is `texture` a frame the display may show: a surface's 2D texture of the presented size, 8-bit BGRA?
static bool shadowCandidate(NBTexture *texture,bool *displayFrame) {
 if(!texture.surface || texture.textureType!=MTLTextureType2D || texture.sampleCount!=1)return false;
 std::lock_guard<std::mutex> lock(gShadowLock);
 if(!shadowInfo() || texture.width!=gShadowInfo[2] || texture.height!=gShadowInfo[3])return false;
 *displayFrame=true;   // metal11: a frame for the display, shadow or not
 // metal14 (kernel 0180): one to one (720x1604) or the centred crop (750x1624): the kernel gives the panel as the presented size,
 // there is nothing to scale and no shadow to draw.
 if(gShadowInfo[0]==gShadowInfo[2] && gShadowInfo[1]==gShadowInfo[3])return false;
 if(texture.pixelFormat!=MTLPixelFormatBGRA8Unorm && texture.pixelFormat!=MTLPixelFormatBGRA8Unorm_sRGB)return false;
 return shadowReady();
}

@implementation NBCommandBuffer
- (void)drawShadows {
 for(NBTexture *src in shadowSources) {
  const uint32_t srcId=IOSurfaceGetID(src.surface);
  id<MTLTexture> target=nil;id<MTLRenderPipelineState> pipeline=nil;uint32_t shadowId=0;
  {
   std::lock_guard<std::mutex> lock(gShadowLock);
   if(!shadowReady())return;
   const uint32_t pw=gShadowInfo[0],ph=gShadowInfo[1];
   bool swapped=false;for(int i=4;i<8;i++)swapped|=gShadowInfo[i]==srcId;
   ShadowEntry *entry=nullptr,*oldest=&gShadowEntries[0];
   for(ShadowEntry &e:gShadowEntries){if(e.src==srcId)entry=&e;if(e.usedUs<oldest->usedUs)oldest=&e;}
   // fix12: a surface with a shadow has it drawn every time; the kernel's list only decides who gets one
   if(!entry && !swapped)continue;
   if(!entry) {
    entry=oldest;
    if(entry->src) {
     const uint32_t forget[2]={entry->src,0};(void)sysctlbyname("sweetmali.fbshadow",nullptr,nullptr,(void *)forget,sizeof(forget));
     for(int k=0;k<2;k++){entry->texture[k]=nil;if(entry->surface[k])CFRelease(entry->surface[k]);entry->surface[k]=nullptr;}
    }
    entry->src=srcId;entry->next=0;
   }
   const unsigned k=entry->next;entry->next^=1;entry->usedUs=nowUs();
   if(!entry->texture[k] || entry->texture[k].pixelFormat!=src.pixelFormat) {
    entry->texture[k]=nil;if(entry->surface[k])CFRelease(entry->surface[k]);
    entry->surface[k]=shadowSurface(pw,ph);
    if(entry->surface[k]) {
     MTLTextureDescriptor *d=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:src.pixelFormat width:pw height:ph mipmapped:NO];
     d.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead;d.storageMode=MTLStorageModeShared;
     entry->texture[k]=[(id<MTLDevice>)gDeviceObject newTextureWithDescriptor:d iosurface:entry->surface[k] plane:0];
    }
    const uint64_t made=++gShadowsMade;
    if(made<=8)shadowSay([NSString stringWithFormat:@"native-metal: surface %u (%lux%lu) gets a panel-sized shadow, surface %u (%ux%u)%s",
                          srcId,(unsigned long)src.width,(unsigned long)src.height,entry->surface[k]?IOSurfaceGetID(entry->surface[k]):0,
                          pw,ph,entry->texture[k]?"":": NOT a texture"]);
   }
   target=entry->texture[k];shadowId=entry->surface[k]?IOSurfaceGetID(entry->surface[k]):0;
   pipeline=gShadowPipeline[src.pixelFormat==MTLPixelFormatBGRA8Unorm_sRGB?1:0];
  }
  if(!target || !shadowId || !pipeline)continue;
  MTLRenderPassDescriptor *pass=[MTLRenderPassDescriptor renderPassDescriptor];
  pass.colorAttachments[0].texture=target;pass.colorAttachments[0].loadAction=MTLLoadActionDontCare;
  pass.colorAttachments[0].storeAction=MTLStoreActionStore;
  id<MTLRenderCommandEncoder> encoder=[self renderCommandEncoderWithDescriptor:pass];
  if(!encoder)return;
  [encoder setRenderPipelineState:pipeline];
  [encoder setFragmentTexture:(id<MTLTexture>)src atIndex:0];
  [encoder setFragmentSamplerState:gShadowSampler atIndex:0];
  [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
  [encoder endEncoding];
  shadowPairs.push_back(srcId);shadowPairs.push_back(shadowId);
  const uint64_t drawn=++gShadowsDrawn;
  if((drawn&(drawn-1))==0 || drawn%1024==0)shadowSay([NSString stringWithFormat:@"native-metal: %llu panel-sized shadows drawn",drawn]);
 }
}
- (instancetype)init {
 if((self=[super init])){_scheduledHandlers=[NSMutableArray array];_completedHandlers=[NSMutableArray array];_surfaces=[NSMutableSet set];writtenSurfaces=[NSMutableSet set];_resourceOwners=[NSMutableSet set];_handlers=dispatch_group_create();_schedulingHandlers=dispatch_group_create();}
 if(self)createdUs=nowUs();
 return self;
}
- (void)dealloc {writesOver(self);nmb_command_buffer_release(_handle);}
- (id<MTLCommandQueue>)commandQueue {return (id<MTLCommandQueue>)_queue;}
- (BOOL)retainedReferences {return YES;}
// Protected content is not supported (the runtime's AppleOnlyCall::SetProtectionOptions takes Metal's default only): any other option fails
// the command buffer.
- (uint64_t)protectionOptions {return 0;}
- (void)setProtectionOptions:(uint64_t)options {if(options)[self refuse:[NSString stringWithFormat:@"protection options 0x%llx",options]];}
- (void)refuse:(NSString *)what {
 if(!self.encodeFailure){self.encodeFailure=what;NBLOG(@"native-metal: command buffer refused: %@",what);}
}
- (MTLCommandBufferStatus)status {
 if(self.failedLocally)return MTLCommandBufferStatusError;
 return (MTLCommandBufferStatus)nmb_command_buffer_status(_handle);
}
- (NSError *)error {
 if(self.failedLocally)return nbError(self.encodeFailure);
 if(self.status!=MTLCommandBufferStatusError)return nil;
 char text[512]={};nmb_command_buffer_error(_handle,text,sizeof text);
 return nbError([NSString stringWithUTF8String:text]);
}
// Debug groups and cache hints name work for tools and the driver's caches; they change nothing the GPU computes here.
- (void)pushDebugGroup:(NSString *)name {(void)name;}
- (void)popDebugGroup {}
- (void)encodeCacheHintTag:(uint64_t)tag resourceGroups:(const id __unsafe_unretained [])groups count:(NSUInteger)count {(void)tag;(void)groups;(void)count;}
- (void)encodeCacheHintFinalize:(uint64_t)tag resourceGroups:(const id __unsafe_unretained [])groups count:(NSUInteger)count {(void)tag;(void)groups;(void)count;}
// The kernel driver's own submission times are not recorded: 0 is Metal's answer where they are unavailable.
- (CFTimeInterval)kernelStartTime {return 0;}
- (CFTimeInterval)kernelEndTime {return 0;}
- (BOOL)commitAndWaitUntilSubmitted {[(id<MTLCommandBuffer>)self commit];[self waitUntilScheduled];return !self.failedLocally;}
- (CFTimeInterval)GPUStartTime {return nmb_command_buffer_gpu_time(_handle,false);}
- (CFTimeInterval)GPUEndTime {return nmb_command_buffer_gpu_time(_handle,true);}
/*
 * metal16 (fetchult65): PridePosterExtension (RealityKit particles) died 7 times on
 * "-[NBCommandBuffer userDictionary]: unrecognized selector". Metal SPI: a mutable dictionary kept with the command
 * buffer for its user. With it, the rest of MTLCommandBuffer's public surface the bridge had not got: no error
 * options, no shader logs, the three presentDrawable forms (the drawable is presented once the GPU work is done:
 * nothing else orders another process's reads after this GPU's writes), and the descriptor forms of the compute and
 * blit encoders (sample-buffer attachments: no counters here).
 */
- (NSMutableDictionary *)userDictionary {@synchronized(self){if(!userDictionary)userDictionary=[NSMutableDictionary new];return userDictionary;}}
- (MTLCommandBufferErrorOption)errorOptions {return MTLCommandBufferErrorOptionNone;}
- (id<MTLLogContainer>)logs {return (id<MTLLogContainer>)@[];}
- (void)presentDrawable:(id<MTLDrawable>)drawable {
 [(id<MTLCommandBuffer>)self addCompletedHandler:^(id<MTLCommandBuffer> done){(void)done;[drawable present];}];
}
- (void)presentDrawable:(id<MTLDrawable>)drawable atTime:(CFTimeInterval)time {
 [(id<MTLCommandBuffer>)self addCompletedHandler:^(id<MTLCommandBuffer> done){(void)done;[drawable presentAtTime:time];}];
}
- (void)presentDrawable:(id<MTLDrawable>)drawable afterMinimumDuration:(CFTimeInterval)duration {
 [(id<MTLCommandBuffer>)self addCompletedHandler:^(id<MTLCommandBuffer> done){(void)done;[drawable presentAfterMinimumDuration:duration];}];
}
- (id<MTLComputeCommandEncoder>)computeCommandEncoderWithDescriptor:(MTLComputePassDescriptor *)d {
 return [self computeCommandEncoderWithDispatchType:d.dispatchType];
}
- (id<MTLBlitCommandEncoder>)blitCommandEncoderWithDescriptor:(MTLBlitPassDescriptor *)d {(void)d;return [self blitCommandEncoder];}
- (id)encoder:(NBEncoder *)encoder handle:(NmbEncoder *)handle what:(NSString *)what {
 if(self.committed){[self refuse:[what stringByAppendingString:@" after commit"]];return nil;}
 if(!handle){[self refuse:[NSString stringWithFormat:@"%@: %@",what,lastError()]];return nil;}
 encoder.handle=handle;encoder.commandBuffer=self;return encoder;
}
- (id<MTLComputeCommandEncoder>)computeCommandEncoder {
 return [self encoder:[NBComputeEncoder new] handle:self.committed?nullptr:nmb_compute_encoder_new(_handle) what:@"computeCommandEncoder"];
}
// metal50: a concurrent encoder (its dispatches may overlap, the caller placing the barriers) is made as a serial one, which keeps every
// order it can ask for; refusing it failed the whole command buffer.
- (id<MTLComputeCommandEncoder>)computeCommandEncoderWithDispatchType:(MTLDispatchType)type {
 id<MTLComputeCommandEncoder> encoder=[self computeCommandEncoder];
 ((NBComputeEncoder *)encoder).dispatchType=type;return encoder;
}
- (id<MTLBlitCommandEncoder>)blitCommandEncoder {
 gBlits++;encodedWork.blits++;
 return [self encoder:[NBBlitEncoder new] handle:self.committed?nullptr:nmb_blit_encoder_new(_handle) what:@"blitCommandEncoder"];
}
- (id<MTLRenderCommandEncoder>)renderCommandEncoderWithDescriptor:(MTLRenderPassDescriptor *)d {
 NmbRenderPassDescriptor pass={};
 notePassShape(d);      // metal5
 {
  id<MTLTexture> first=d.colorAttachments[0].texture;
  if(first) {
   const uint64_t pixels=(uint64_t)first.width*first.height;
   gPasses++;gPassPixels+=pixels;encodedWork.passes++;encodedWork.pixels+=pixels;
   uint64_t seen=gBiggestPass.load();while(pixels>seen && !gBiggestPass.compare_exchange_weak(seen,pixels)){}
   if(pixels>=2000000)gFullScreenPasses++;
  }
 }
 auto attachment=[&](MTLRenderPassAttachmentDescriptor *a,NmbPassAttachment &out)->bool {
  if(!a.texture)return true;
  if(![(id)a.texture isKindOfClass:[NBTexture class]])return false;
  NBTexture *texture=(NBTexture *)a.texture;if(texture.surface){[_surfaces addObject:texture];[writtenSurfaces addObject:texture];}
  [_resourceOwners addObject:texture];
  out.texture=texture.handle;out.level=a.level;out.slice=a.slice;out.depth_plane=a.depthPlane;out.load=a.loadAction;out.store=a.storeAction;
  if(a.resolveTexture) {   // metal50: without it a multisampled pass was drawn and its picture never written
   if(![(id)a.resolveTexture isKindOfClass:[NBTexture class]])return false;
   NBTexture *resolve=(NBTexture *)a.resolveTexture;if(resolve.surface){[_surfaces addObject:resolve];[writtenSurfaces addObject:resolve];}
   own(self,resolve);
   out.resolve_texture=resolve.handle;out.resolve_level=a.resolveLevel;out.resolve_slice=a.resolveSlice;out.resolve_depth_plane=a.resolveDepthPlane;
  }
  return true;
 };
 for(unsigned i=0;i<8;i++) {
  MTLRenderPassColorAttachmentDescriptor *c=d.colorAttachments[i];
  if(!attachment(c,pass.colors[i])){[self refuse:@"foreign color attachment"];return nil;}
  pass.colors[i].clear[0]=c.clearColor.red;pass.colors[i].clear[1]=c.clearColor.green;pass.colors[i].clear[2]=c.clearColor.blue;pass.colors[i].clear[3]=c.clearColor.alpha;
 }
 if(!attachment(d.depthAttachment,pass.depth) || !attachment(d.stencilAttachment,pass.stencil)){[self refuse:@"foreign depth/stencil attachment"];return nil;}
 pass.depth.clear[0]=d.depthAttachment.clearDepth;pass.stencil.clear[0]=d.stencilAttachment.clearStencil;
 pass.depth.resolve_filter=(uint64_t)d.depthAttachment.depthResolveFilter;pass.stencil.resolve_filter=(uint64_t)d.stencilAttachment.stencilResolveFilter;
 pass.width=d.renderTargetWidth;pass.height=d.renderTargetHeight;pass.array_length=d.renderTargetArrayLength;pass.samples=heldSamples(d.defaultRasterSampleCount);
 {   // metal10: a frame the display may show gets its shadow drawn at the end of this command buffer
  id first=d.colorAttachments[0].resolveTexture?:d.colorAttachments[0].texture;   // metal50: a multisampled frame is shown resolved
  if(first && !self.committed && shadowCandidate((NBTexture *)first,&displayFrame)) {
   if(!shadowSources)shadowSources=[NSMutableArray array];
   if(![shadowSources containsObject:first])[shadowSources addObject:first];
  }
 }
 if(d.visibilityResultBuffer) {
  if(![(id)d.visibilityResultBuffer isKindOfClass:[NBBuffer class]]){[self refuse:@"foreign visibility result buffer"];return nil;}
  [_resourceOwners addObject:d.visibilityResultBuffer];writes(self,(NBBuffer *)d.visibilityResultBuffer);
  pass.visibility=[(NBBuffer *)d.visibilityResultBuffer handle];
 }
 return [self encoder:[NBRenderEncoder new] handle:self.committed?nullptr:nmb_render_encoder_new(_handle,&pass) what:@"renderCommandEncoder"];
}
- (void)addScheduledHandler:(MTLCommandBufferHandler)block {if(block)@synchronized(self){[_scheduledHandlers addObject:[block copy]];}}
- (void)addCompletedHandler:(MTLCommandBufferHandler)block {if(block)@synchronized(self){[_completedHandlers addObject:[block copy]];}}
- (void)enqueue {}
- (void)event:(id<MTLEvent>)event value:(uint64_t)value signal:(bool)signal {
 if(![(id)event isKindOfClass:[NBEvent class]]){[self refuse:@"foreign event"];return;}
 if(self.committed){[self refuse:@"event encoded after commit"];return;}
 NmbEvent *handle=[(NBEvent *)event handle];
 if(!(signal?nmb_command_buffer_signal_event(_handle,handle,value):nmb_command_buffer_wait_event(_handle,handle,value)))
  [self refuse:[NSString stringWithFormat:@"%s: %@",signal?"encodeSignalEvent":"encodeWaitForEvent",lastError()]];
}
- (void)encodeSignalEvent:(id<MTLEvent>)event value:(uint64_t)value {[self event:event value:value signal:true];}
- (void)encodeWaitForEvent:(id<MTLEvent>)event value:(uint64_t)value {[self event:event value:value signal:false];}
// The runtime has submitted the work. Deliver scheduling without waiting for GPU completion.
- (void)didSchedule {
 {
  const uint64_t took=nowUs()-self.committedUs;
  std::lock_guard<std::mutex> lock(gCommitLock);
  CommitRecord &r=gCommitRing[self.commitIndex%32];
  if(r.index==self.commitIndex)r.scheduledUs=took;
 }
 NSArray *handlers;
 @synchronized(self){
  _schedulingDelivered=YES;handlers=[_scheduledHandlers copy];[_scheduledHandlers removeAllObjects];
 }
 void (^run)(void)=^{
  for(MTLCommandBufferHandler block in handlers)block((id<MTLCommandBuffer>)self);
  dispatch_group_leave(self->_schedulingHandlers);
 };
 // Run on the runtime's scheduled-handler thread, preserving its ordering and own-wait
 // deadlock checks. The queue's completionQueue routes completed handlers only.
 run();
}
// After completion (or a refusal): invalidate the CPU's view of imported surfaces, then completed handlers, once.
- (void)finish {
 flushSurfaces(writtenSurfaces,_resourceOwners,writtenSurfaces);   // metal14: what the GPU may have written
 writesOver(self);   // metal52: before its buffers may go
 // Actual GPU completion (or a local refusal that never submitted) is the
 // release point. A retained completed command must not pin every old frame.
 [_surfaces removeAllObjects];[writtenSurfaces removeAllObjects];memset(held,0,sizeof held);[_resourceOwners removeAllObjects];
 @synchronized(gInFlight){[gInFlight removeObject:self];}
 NSArray *completedHandlers;
 @synchronized(self){
  // A frontend refusal or a failed submission never scheduled. Unblock its waiter without inventing a scheduled event.
  if(!_schedulingDelivered){_schedulingDelivered=YES;[_scheduledHandlers removeAllObjects];dispatch_group_leave(_schedulingHandlers);}
  completedHandlers=[_completedHandlers copy];[_completedHandlers removeAllObjects];
 }
 void (^run)(void)=^{
  for(MTLCommandBufferHandler block in completedHandlers)block((id<MTLCommandBuffer>)self);
  dispatch_group_leave(self->_handlers);
 };
 dispatch_queue_t queue=_queue.completionQueue;
 if(queue)dispatch_async(queue,run);else run();
}
- (void)commit {
 if(self.committed){NBLOG(@"native-metal: commit twice");return;}
 const uint64_t commitBegan=nowUs();   // metal17
 if(shadowSources.count && !self.encodeFailure)[self drawShadows];   // metal10, before the commit: same submission
 self.committed=YES;
 self.committedUs=nowUs();
 {
  std::lock_guard<std::mutex> lock(gCommitLock);
  // Assign once under the same lock as publication. A concurrent commit cannot reuse this index.
  const uint32_t index=(uint32_t)(gCommits.fetch_add(1)+1);self.commitIndex=index;
  CommitRecord &r=gCommitRing[index%32];
  r={};r.index=index;r.committedUs=self.committedUs;r.ageUs=self.committedUs-createdUs;r.work=encodedWork;r.submitsAtCommit=gpuSubmits();
 }
 dispatch_group_enter(_handlers);
 dispatch_group_enter(_schedulingHandlers);
 @synchronized(gInFlight){[gInFlight addObject:self];}
 if(!self.encodeFailure) {
  flushSurfaces(_surfaces,_resourceOwners,writtenSurfaces);
  // Completion owns this reference; the runtime orders the non-owning scheduled callback before it.
  void *context=(__bridge_retained void *)self;
  if(nmb_command_buffer_on_completed(_handle,completed,context) &&
     nmb_command_buffer_on_scheduled(_handle,scheduled,context) && nmb_command_buffer_commit(_handle)) {
   for(size_t i=0;i+1<shadowPairs.size();i+=2) {   // metal10: the kernel copies the shadow one to one at the src's next swap
    const uint32_t pair[2]={shadowPairs[i],shadowPairs[i+1]};
    (void)sysctlbyname("sweetmali.fbshadow",nullptr,nullptr,(void *)pair,sizeof(pair));
   }
   shadowPairs.clear();
   if(displayFrame)paceFrame(self.committedUs-createdUs,nowUs()-commitBegan);
   return;
  }
  (void)CFBridgingRelease(context);   // refused registration/commit cannot call the registered handlers
  [self refuse:[@"commit: " stringByAppendingString:lastError()]];
 }
 self.failedLocally=YES;gCommitFailures++;
 dispatch_async(dispatch_get_global_queue(QOS_CLASS_DEFAULT,0),^{[self finish];});
}
- (void)waitUntilCompleted {
 if(!self.committed)return;
 const uint64_t began=nowUs();
 if(!self.failedLocally)nmb_command_buffer_wait(_handle,0);
 dispatch_group_wait(_handlers,DISPATCH_TIME_FOREVER);
 gTimeWaitCompleted.add(began);
}
- (void)waitUntilScheduled {
 if(!self.committed)return;
 const uint64_t began=nowUs();
 if(!self.failedLocally && !nmb_command_buffer_wait_scheduled(_handle)){
  NBLOG(@"native-metal: waitUntilScheduled refused: %@",lastError());return;
 }
 dispatch_group_wait(_schedulingHandlers,DISPATCH_TIME_FOREVER);
 gTimeWaitScheduled.add(began);
}
@end
static void scheduled(void *context) {[(__bridge NBCommandBuffer *)context didSchedule];}
// The runtime's completion: the command buffer's own reference, taken at commit, is given back here.
static void completed(void *context) {
 gCompleted++;
 NBCommandBuffer *commandBuffer=(__bridge_transfer NBCommandBuffer *)context;
 {
  const uint64_t took=nowUs()-commandBuffer.committedUs;
  gTimeEncodeToCommit.count++;gTimeEncodeToCommit.total+=took;
  uint64_t seen=gTimeEncodeToCommit.slowest.load();while(took>seen && !gTimeEncodeToCommit.slowest.compare_exchange_weak(seen,took)){}
  std::lock_guard<std::mutex> lock(gCommitLock);
  CommitRecord &r=gCommitRing[commandBuffer.commitIndex%32];
  if(r.index==commandBuffer.commitIndex){r.callbackUs=took;r.chains=(uint32_t)(gpuSubmits()-r.submitsAtCommit);}
 }
 if(commandBuffer->displayFrame)frameDone(nowUs()-commandBuffer.committedUs);   // metal17
 [commandBuffer finish];
}

@implementation NBQueue
- (void)dealloc {nmb_queue_release(_handle);}
- (id<MTLCommandBuffer>)commandBuffer {
 NmbCommandBuffer *handle=nmb_command_buffer_new(_handle);
 if(!handle){NBLOG(@"native-metal: commandBuffer refused: %@",lastError());return nil;}
 NBCommandBuffer *commandBuffer=[NBCommandBuffer new];commandBuffer.handle=handle;commandBuffer.queue=self;return (id<MTLCommandBuffer>)commandBuffer;
}
- (id<MTLCommandBuffer>)commandBufferWithUnretainedReferences {return [self commandBuffer];}
- (void)setSubmissionQueue:(dispatch_queue_t)queue {(void)queue;}   // submission happens on the caller's thread here
// setCompletionQueue: is the property's setter.
// GPU priorities are not applied (one hardware queue): reported as not applied.
- (BOOL)setGPUPriority:(NSUInteger)priority {(void)priority;return NO;}
- (BOOL)setBackgroundGPUPriority:(NSUInteger)priority {(void)priority;return NO;}
- (id<MTLCommandBuffer>)commandBufferWithDescriptor:(MTLCommandBufferDescriptor *)d {(void)d;return [self commandBuffer];}
@end

// ---- the device ----
template <typename T> static T failWith(NSError **error,NSString *what,T value) {
 noteProblem([NSString stringWithFormat:@"%@: %@",what,lastError()]);
 // metal14: said in the log too (AegirPoster's refusals left no line), the first 24 and every 100th after
 static std::atomic<uint64_t> failures{0};
 const uint64_t n=++failures;
 if(n<=24 || n%100==0)sm2_logs([NSString stringWithFormat:@"native-metal: %@ refused (#%llu): %@",what,(unsigned long long)n,lastError()].UTF8String);
 if(error)*error=nbError([NSString stringWithFormat:@"%@: %@",what,lastError()]);
 return value;
}
// Which of QuartzCore's paths asked for a pipeline (int-153: every one was made synchronously on its render thread and no generic pipeline
// was ever asked for): its return addresses as offsets from its image header (header 0x189429000 in the 21H461 cache, so offset +
// 0x189429000 is the address in that image's disassembly), the global feature flags it ORs into every context's flags, and its
// CA_DISABLE_GENERIC_SHADERS, CA_FORCE_GENERIC_SHADERS and CA_DISABLE_PRECOMPILED_PIPELINES debug options (ca_debug_options +0x55..0x57,
// read only where dladdr places that address in QuartzCore).
static std::string quartzCoreCallers() {
 /* SweetMetal2 (iOS 16.7): only the return addresses into QuartzCore, as offsets from its header. UniXNU's version also read
  * MetalContext fields and debug bytes at iPadOS 17.7.11 (21H461) offsets, which mean nothing here. */
 void *frames[24];const int n=backtrace(frames,24);
 std::string out="qc";char item[32];unsigned kept=0;
 for(int i=0;i<n && kept<8;i++) {
  Dl_info info{};
  if(!dladdr(frames[i],&info) || !info.dli_fname || !strstr(info.dli_fname,"/QuartzCore"))continue;
  snprintf(item,sizeof item," %lx",(unsigned long)((uintptr_t)frames[i]-(uintptr_t)info.dli_fbase));out+=item;++kept;
 }
 return out;
}
// What a creation cost beyond its wall time (int-156: a translation the host does in 6 ms took 665 ms on the tablet, whose single core is
// as fast): this thread's CPU time (user and system, microseconds) and the task's page faults, page-ins and context switches. A creation
// whose CPU time is near its wall time computed; one whose faults are many paid the 4 KiB fault path; one far below it waited.
struct NBCost {
 uint64_t user=0,system=0;int64_t faults=0,pageins=0,switches=0;
 static NBCost now() {
  NBCost c;thread_basic_info_data_t t{};mach_msg_type_number_t n=THREAD_BASIC_INFO_COUNT;mach_port_t self=mach_thread_self();
  if(thread_info(self,THREAD_BASIC_INFO,(thread_info_t)&t,&n)==KERN_SUCCESS) {
   c.user=(uint64_t)t.user_time.seconds*1000000+t.user_time.microseconds;c.system=(uint64_t)t.system_time.seconds*1000000+t.system_time.microseconds;
  }
  mach_port_deallocate(mach_task_self(),self);
  task_events_info_data_t e{};n=TASK_EVENTS_INFO_COUNT;
  if(task_info(mach_task_self(),TASK_EVENTS_INFO,(task_info_t)&e,&n)==KERN_SUCCESS){c.faults=e.faults;c.pageins=e.pageins;c.switches=e.csw;}
  return c;
 }
 std::string since(const NBCost &b) const {
  char text[128];snprintf(text,sizeof text," cpu=%llu sys=%llu flt=%lld pin=%lld csw=%lld",(unsigned long long)(user+system-b.user-b.system),
      (unsigned long long)(system-b.system),(long long)(faults-b.faults),(long long)(pageins-b.pageins),(long long)(switches-b.switches));
  return text;
 }
};
// One journal line of a render pipeline creation begun at `began` (microseconds), `refused` its refusal or null. The label is the
// caller's name for the pipeline (QuartzCore's: its spec's encoded name).
static void journalRenderPipeline(MTLRenderPipelineDescriptor *d,uint64_t began,const char *refused,const std::string &cost) {
 if(gJournalPath.empty())return;
 const uint64_t ended=nowUs();uint64_t tid=0;pthread_threadid_np(nullptr,&tid);
 char head[256];
 snprintf(head,sizeof head,"R t=%llu tid=%llu main=%d us=%llu ok=%d samples=%lu topo=%lu ds=%lu/%lu",(unsigned long long)((began-gJournalBegan)/1000),
     (unsigned long long)tid,pthread_main_np(),(unsigned long long)(ended-began),refused?0:1,(unsigned long)d.rasterSampleCount,
     (unsigned long)d.inputPrimitiveTopology,(unsigned long)d.depthAttachmentPixelFormat,(unsigned long)d.stencilAttachmentPixelFormat);
 std::string line=head;
 line+=cost;
 line+=" label=";line+=d.label.length?d.label.UTF8String:"-";
 for(unsigned i=0;i<8;i++) {
  MTLRenderPipelineColorAttachmentDescriptor *a=d.colorAttachments[i];if(a.pixelFormat==MTLPixelFormatInvalid)continue;
  snprintf(head,sizeof head," c%u=%lu:%lu:%d:%lu:%lu:%lu:%lu:%lu:%lu",i,(unsigned long)a.pixelFormat,(unsigned long)a.writeMask,(int)a.blendingEnabled,
      (unsigned long)a.sourceRGBBlendFactor,(unsigned long)a.destinationRGBBlendFactor,(unsigned long)a.rgbBlendOperation,(unsigned long)a.sourceAlphaBlendFactor,
      (unsigned long)a.destinationAlphaBlendFactor,(unsigned long)a.alphaBlendOperation);
  line+=head;
 }
 if(MTLVertexDescriptor *v=d.vertexDescriptor)for(unsigned i=0;i<31;i++) {
  MTLVertexAttributeDescriptor *a=v.attributes[i];if(a.format==MTLVertexFormatInvalid)continue;
  MTLVertexBufferLayoutDescriptor *l=v.layouts[a.bufferIndex<31?a.bufferIndex:0];
  snprintf(head,sizeof head," a%u=%lu:%lu:%lu:%lu:%lu:%lu",i,(unsigned long)a.format,(unsigned long)a.offset,(unsigned long)a.bufferIndex,(unsigned long)l.stride,
      (unsigned long)l.stepFunction,(unsigned long)l.stepRate);
  line+=head;
 }
 NBFunction *vf=[(id)d.vertexFunction isKindOfClass:[NBFunction class]]?(NBFunction *)d.vertexFunction:nil;
 NBFunction *ff=[(id)d.fragmentFunction isKindOfClass:[NBFunction class]]?(NBFunction *)d.fragmentFunction:nil;
 line+=" | v ";line+=vf?vf.name.UTF8String:"-";line+=" ";line+=vf?vf.constantsText:"";
 line+=" | f ";line+=ff?ff.name.UTF8String:"-";line+=" ";line+=ff?ff.constantsText:"";
 if(refused){line+=" | refused ";line+=refused;}
 line+=" | ";line+=quartzCoreCallers();
 for(char &c:line)if(c=='\n')c=' ';
 journal(line);
}
// A render pipeline descriptor in the bridge's form; false, with the error, for a function of another device.
static bool renderDescriptor(MTLRenderPipelineDescriptor *d,NmbRenderPipelineDescriptor *p,NSError **error) {
 if(![(id)d.vertexFunction isKindOfClass:[NBFunction class]] || (d.fragmentFunction && ![(id)d.fragmentFunction isKindOfClass:[NBFunction class]])) {
  if(error)*error=nbError(@"foreign function");return false;
 }
 if(![(NBFunction *)d.vertexFunction handle] || (d.fragmentFunction && ![(NBFunction *)d.fragmentFunction handle])) {
  if(error)*error=nbError(@"a Core Image kernel function is only stitched");return false;
 }
 p->vertex=[(NBFunction *)d.vertexFunction handle];p->fragment=d.fragmentFunction?[(NBFunction *)d.fragmentFunction handle]:nullptr;
 for(unsigned i=0;i<8;i++) {
  MTLRenderPipelineColorAttachmentDescriptor *a=d.colorAttachments[i];
  p->colors[i]={(uint64_t)dexr(a.pixelFormat),(uint64_t)a.writeMask,(uint64_t)a.blendingEnabled,(uint64_t)a.sourceRGBBlendFactor,(uint64_t)a.destinationRGBBlendFactor,
      (uint64_t)a.rgbBlendOperation,(uint64_t)a.sourceAlphaBlendFactor,(uint64_t)a.destinationAlphaBlendFactor,(uint64_t)a.alphaBlendOperation};
 }
 p->depth_format=d.depthAttachmentPixelFormat;p->stencil_format=d.stencilAttachmentPixelFormat;p->samples=heldSamples(d.rasterSampleCount);
 p->topology=d.inputPrimitiveTopology;p->rasterization=d.rasterizationEnabled;
 if(MTLVertexDescriptor *v=d.vertexDescriptor) {
  for(unsigned i=0;i<31;i++) {
   MTLVertexAttributeDescriptor *a=v.attributes[i];if(a.format==MTLVertexFormatInvalid)continue;
   p->vertex_inputs=1;p->attributes[i]={(uint64_t)a.format,a.offset,a.bufferIndex};
   if(a.bufferIndex<31){MTLVertexBufferLayoutDescriptor *l=v.layouts[a.bufferIndex];p->layouts[a.bufferIndex]={l.stride,(uint64_t)l.stepFunction,l.stepRate};}
  }
 }
 // metal50
 p->alpha_to_coverage=d.alphaToCoverageEnabled;p->alpha_to_one=d.alphaToOneEnabled;p->indirect=d.supportIndirectCommandBuffers;
 if(nmb_function_patch_type(p->vertex)!=MTLPatchTypeNone)
  p->tessellation={1,d.maxTessellationFactor,(uint64_t)d.tessellationPartitionMode,(uint64_t)d.tessellationFactorFormat,
      (uint64_t)d.tessellationFactorStepFunction,(uint64_t)d.tessellationOutputWindingOrder,(uint64_t)d.tessellationControlPointIndexType,
      (uint64_t)d.tessellationFactorScaleEnabled};
 return true;
}

// ---- heaps ----
// Metal heaps over the runtime's: an automatic heap places each resource, a placement heap takes an offset. Resources made from one keep it
// alive (their `heap`); a heap's resources share its storage mode, CPU cache mode and (here) hazard tracking mode.
@interface NBHeap : NBObject
@property(nonatomic) NmbHeap *handle;
@property(nonatomic) MTLResourceOptions options;
@property(nonatomic) MTLHeapType heapType;
@end
@implementation NBHeap
- (void)dealloc {nmb_heap_release(_handle);}
- (NSUInteger)size {return nmb_heap_size(_handle);}
- (NSUInteger)usedSize {return nmb_heap_used_size(_handle);}
- (NSUInteger)currentAllocatedSize {return nmb_heap_allocated_size(_handle);}
- (NSUInteger)maxAvailableSizeWithAlignment:(NSUInteger)alignment {return nmb_heap_max_available_size(_handle,alignment);}
- (MTLResourceOptions)resourceOptions {return _options;}
- (MTLStorageMode)storageMode {return (MTLStorageMode)((_options&MTLResourceStorageModeMask)>>MTLResourceStorageModeShift);}
- (MTLCPUCacheMode)cpuCacheMode {return (MTLCPUCacheMode)((_options&MTLResourceCPUCacheModeMask)>>MTLResourceCPUCacheModeShift);}
- (MTLHazardTrackingMode)hazardTrackingMode {return (MTLHazardTrackingMode)((_options&MTLResourceHazardTrackingModeMask)>>MTLResourceHazardTrackingModeShift);}
- (MTLHeapType)type {return _heapType;}
- (uint64_t)protectionOptions {return 0;}
- (MTLPurgeableState)setPurgeableState:(MTLPurgeableState)state {
 const uint64_t answer=nmb_heap_set_purgeable_state(_handle,state);
 if(!answer)NBLOG(@"native-metal: heap setPurgeableState refused: %@",lastError());
 return (MTLPurgeableState)answer;
}
- (id<MTLBuffer>)bufferWithLength:(NSUInteger)length options:(MTLResourceOptions)options offset:(uint64_t)offset {
 NmbBuffer *handle=nmb_heap_new_buffer(_handle,length,options,offset);
 if(!handle){NBLOG(@"native-metal: heap buffer refused: %@",lastError());return nil;}
 NBBuffer *buffer=[NBBuffer new];buffer.handle=handle;buffer.options=options;buffer.parentHeap=(id<MTLHeap>)self;
 buffer.heapOffset=offset==UINT64_MAX?0:offset;return (id<MTLBuffer>)buffer;
}
- (id<MTLBuffer>)newBufferWithLength:(NSUInteger)length options:(MTLResourceOptions)options {return [self bufferWithLength:length options:options offset:UINT64_MAX];}
- (id<MTLBuffer>)newBufferWithLength:(NSUInteger)length options:(MTLResourceOptions)options offset:(NSUInteger)offset {
 return [self bufferWithLength:length options:options offset:offset];
}
- (id<MTLTexture>)textureWithDescriptor:(MTLTextureDescriptor *)d offset:(uint64_t)offset {
 NmbTextureDescriptor descriptor;if(!textureDescriptor(d,&descriptor,true))return nil;
 NmbTexture *handle=nmb_heap_new_texture(_handle,&descriptor,offset);
 if(!handle){NBLOG(@"native-metal: heap texture refused: %@",lastError());return nil;}
 NBTexture *texture=[NBTexture new];texture.handle=handle;nmb_texture_describe(handle,&descriptor);texture.descriptor=descriptor;
 texture.parentHeap=(id<MTLHeap>)self;texture.heapOffset=offset==UINT64_MAX?0:offset;return (id<MTLTexture>)texture;
}
- (id<MTLTexture>)newTextureWithDescriptor:(MTLTextureDescriptor *)d {return [self textureWithDescriptor:d offset:UINT64_MAX];}
- (id<MTLTexture>)newTextureWithDescriptor:(MTLTextureDescriptor *)d offset:(NSUInteger)offset {return [self textureWithDescriptor:d offset:offset];}
@end
// Apple's SPI resource groups name resources for cache hints (encodeCacheHintTag:/Finalize:); a group only keeps its resources alive.
@interface NBResourceGroup : NBObject
@property(nonatomic,strong) NSArray *resources;
@end
@implementation NBResourceGroup
@end

// Creation and archive population must use the same complete supported descriptor.
static bool computeDescriptor(MTLComputePipelineDescriptor *d,NmbComputePipelineDescriptor *p,NSError **error) {
 if(!d || ![(id)d.computeFunction isKindOfClass:[NBFunction class]] || ![(NBFunction *)d.computeFunction handle]){if(error)*error=nbError(@"foreign compute function");return false;}
 // Metal may materialize empty stage/linked descriptors on access. Preserve the
 // default meaning while refusing state this frontend cannot yet represent.
 MTLStageInputOutputDescriptor *stage=d.stageInputDescriptor;
 bool empty=!stage || (stage.indexType==MTLIndexTypeUInt16 && stage.indexBufferIndex==0);
 for(NSUInteger index=0;stage && index<31;++index) {
  MTLAttributeDescriptor *a=stage.attributes[index];MTLBufferLayoutDescriptor *b=stage.layouts[index];
  empty=empty && a.format==MTLAttributeFormatInvalid && !a.offset && !a.bufferIndex && !b.stride &&
        b.stepFunction==MTLStepFunctionPerVertex && b.stepRate==1;
 }
 if(!empty){if(error)*error=nbError(@"compute stage inputs are not implemented");return false;}
 MTLLinkedFunctions *linked=d.linkedFunctions;
 if(linked.functions.count || linked.binaryFunctions.count || linked.privateFunctions.count || linked.groups.count ||
    d.preloadedLibraries.count || d.insertLibraries.count) {
  if(error)*error=nbError(@"compute linked/dynamic libraries are not implemented");return false;
 }
 p->function=[(NBFunction *)d.computeFunction handle];p->max_threads=d.maxTotalThreadsPerThreadgroup;
 p->multiple_of_execution_width=d.threadGroupSizeIsMultipleOfThreadExecutionWidth;p->indirect=d.supportIndirectCommandBuffers;
 p->max_call_stack_depth=d.maxCallStackDepth;p->adding_binary_functions=d.supportAddingBinaryFunctions;
 for(NSUInteger index=0;index<31;++index)p->mutability[index]=d.buffers[index].mutability;
 return true;
}

// ---- binary archives ----
@interface NBBinaryArchive : NBObject
@property(nonatomic) NmbBinaryArchive *handle;
@end
@implementation NBBinaryArchive
- (void)dealloc {nmb_binary_archive_release(_handle);}
- (NSUInteger)options {return 0;}
- (BOOL)addRenderPipelineFunctionsWithDescriptor:(MTLRenderPipelineDescriptor *)d error:(NSError **)error {
 auto *p=new NmbRenderPipelineDescriptor();
 const bool ok=renderDescriptor(d,p,error) && nmb_binary_archive_add_render(_handle,p);delete p;
 if(!ok)return failWith<BOOL>(error,@"archive render pipeline",NO);
 if(error)*error=nil;return YES;
}
- (BOOL)addComputePipelineFunctionsWithDescriptor:(MTLComputePipelineDescriptor *)d error:(NSError **)error {
 NmbComputePipelineDescriptor p={};if(!computeDescriptor(d,&p,error))return NO;
 if(!nmb_binary_archive_add_compute_descriptor(_handle,&p))return failWith<BOOL>(error,@"archive compute pipeline",NO);
 if(error)*error=nil;return YES;
}
- (BOOL)serializeToURL:(NSURL *)url error:(NSError **)error {
 if(!url.isFileURL){if(error)*error=nbError(@"a file URL is required");return NO;}
 if(!nmb_binary_archive_serialize(_handle,url.fileSystemRepresentation))return failWith<BOOL>(error,@"archive serialize",NO);
 if(error)*error=nil;return YES;
}
@end

static bool pipelineArchives(NSArray *list,std::vector<NmbBinaryArchive *> &archives,NSError **error) {
 for(id archive in list) {
  if(![archive isKindOfClass:[NBBinaryArchive class]]){if(error)*error=nbError(@"foreign binary archive");return false;}
  archives.push_back([(NBBinaryArchive *)archive handle]);
 }
 return true;
}

// metal50 (NativeBridgeMetalMore.inc): what a pipeline's functions take, where the caller asks.
static bool wantsReflection(MTLPipelineOption options) {return options&(MTLPipelineOptionArgumentInfo|MTLPipelineOptionBufferTypeInfo);}
static id renderReflection(const NmbRenderPipelineDescriptor *p);
static id computeReflection(const NmbComputePipelineDescriptor *p);
@interface NBDeviceMethods : NSObject
@end
// Bytes of one texel of the uncompressed formats Core Animation and RenderBox use (4 for the rest).
static uint64_t sweetTexelBytes(MTLPixelFormat f) {
 switch((NSUInteger)f) {
 case 1: case 10: case 11: case 12: case 13: case 14: return 1;
 case 20: case 22: case 23: case 24: case 25: case 30: case 32: case 33: case 34: case 40: case 41: case 42: case 43: return 2;
 case 103: case 104: case 105: case 110: case 111: case 112: case 113: case 114: case 115: case 552: case 553: return 8;
 case 123: case 124: case 125: return 16;
 default: return 4;
 }
}
typedef struct {uint64_t w[2];} SweetWatermark;   /* AGXTextureLayout's {?=[2Q]} watermark */
// Block footprint and bytes of the compressed formats the A640 samples (ASTC LDR/sRGB, ETC2/EAC); false for the rest.
static bool sweetBlock(MTLPixelFormat f, uint32_t *bw, uint32_t *bh, uint32_t *bytes) {
 static const uint8_t astc[][2] = {{4,4},{5,4},{5,5},{6,5},{6,6},{0,0},{8,5},{8,6},{8,8},{10,5},{10,6},{10,8},{10,10},{12,10},{12,12}};
 const NSUInteger n = (NSUInteger)f;
 if((n >= 186 && n <= 200) || (n >= 204 && n <= 218)) {
  const NSUInteger i = n >= 204 ? n - 204 : n - 186;
  if(!astc[i][0]) return false;
  *bw = astc[i][0]; *bh = astc[i][1]; *bytes = 16; return true;
 }
 switch(n) {
 case 170: case 172: case 180: case 181: case 182: case 183: *bw = 4; *bh = 4; *bytes = 8; return true;   /* EAC R11, ETC2 RGB8(A1) */
 case 174: case 176: case 178: case 179: *bw = 4; *bh = 4; *bytes = 16; return true;                          /* EAC RG11, RGBA8 */
 default: return false;
 }
}
// Keeps a no-copy texture's memory owner until the texture goes (its deallocator runs then).
@interface SweetMemoryOwner : NSObject
@property(nonatomic,copy) void (^deallocator)(void *,NSUInteger);
@property(nonatomic) void *bytes;
@property(nonatomic) NSUInteger length;
@end
@implementation SweetMemoryOwner
- (void)dealloc {if(_deallocator)_deallocator(_bytes,_length);}
@end
static char sweetMemoryOwnerKey;
// SweetMetal2's MTLTextureLayout (Metal SPI: AGXTextureLayout's protocol on Apple's GPUs): a linear layout of `row`-byte rows.
@interface SweetTextureLayout : NSObject
- (instancetype)initWithRow:(uint64_t)row height:(uint64_t)height texel:(uint64_t)texel;
- (instancetype)initWithBlocks:(uint32_t)bw by:(uint32_t)bh bytes:(uint32_t)bytes width:(uint64_t)width height:(uint64_t)height;
@end
@implementation SweetTextureLayout {
 uint64_t _row,_height,_texel;
 uint32_t _bw,_bh;     /* block footprint (1x1 uncompressed); _height and _texel count block rows and block bytes */
}
- (instancetype)initWithRow:(uint64_t)row height:(uint64_t)height texel:(uint64_t)texel {
 if((self=[super init])){_row=row;_height=height;_texel=texel?texel:4;_bw=_bh=1;}
 return self;
}
- (instancetype)initWithBlocks:(uint32_t)bw by:(uint32_t)bh bytes:(uint32_t)bytes width:(uint64_t)width height:(uint64_t)height {
 if((self=[super init])){_bw=bw;_bh=bh;_texel=bytes;_row=(width+bw-1)/bw*bytes;_height=(height+bh-1)/bh;}
 return self;
}
- (NSUInteger)size {const uint64_t page=(uint64_t)getpagesize();return (NSUInteger)((_row*_height+page-1)&~(page-1));}
- (NSUInteger)alignment {return (NSUInteger)getpagesize();}
- (MTLSize)copyGranularity {return MTLSizeMake(_bw,_bh,1);}
- (SweetWatermark)watermark {SweetWatermark none={{0,0}};return none;}
- (void)initializeTextureMemory:(void *)memory {(void)memory;}
- (void)finalizeTextureMemory:(void *)memory {(void)memory;}
- (void)copyFromLinearBytes:(const void *)src linearOffset:(NSUInteger)offset linearBytesPerRow:(NSUInteger)srcRow linearBytesPerImage:(NSUInteger)image
            toTextureMemory:(void *)dst textureSlice:(NSUInteger)slice textureLevel:(NSUInteger)level textureRegion:(MTLRegion)r {
 (void)image;if(slice || level)return;
 const NSUInteger x0=r.origin.x/_bw,y0=r.origin.y/_bh,w=(r.size.width+_bw-1)/_bw,h=(r.size.height+_bh-1)/_bh;
 for(NSUInteger y=0;y<h && y0+y<_height;y++)
  memcpy((uint8_t *)dst+(y0+y)*_row+x0*_texel,(const uint8_t *)src+offset+y*srcRow,w*_texel);
}
- (void)copyFromTextureMemory:(const void *)src textureSlice:(NSUInteger)slice textureLevel:(NSUInteger)level textureRegion:(MTLRegion)r
              toLinearBytes:(void *)dst linearOffset:(NSUInteger)offset linearBytesPerRow:(NSUInteger)dstRow linearBytesPerImage:(NSUInteger)image {
 (void)image;if(slice || level)return;
 const NSUInteger x0=r.origin.x/_bw,y0=r.origin.y/_bh,w=(r.size.width+_bw-1)/_bw,h=(r.size.height+_bh-1)/_bh;
 for(NSUInteger y=0;y<h && y0+y<_height;y++)
  memcpy((uint8_t *)dst+offset+y*dstRow,(const uint8_t *)src+(y0+y)*_row+x0*_texel,w*_texel);
}
@end
@implementation NBDeviceMethods
- (NSString *)name {return gName;}
- (uint64_t)registryID {return gRegistryID;}
- (NSUInteger)maxBufferLength {return nmb_device_max_buffer_length(gDevice);}
- (BOOL)hasUnifiedMemory {return YES;}
// 2026-11-26: Settings died on it ("-[NativeBridgeMetalDevice sharedMemorySize]: unrecognized selector", round af):
// a private MTLDevice property, the memory the GPU shares with the processor. Unified memory: all of it.
- (uint64_t)sharedMemorySize {uint64_t mem=0;size_t len=sizeof mem;sysctlbyname("hw.memsize",&mem,&len,NULL,0);return mem;}
// metal16: Messages and Settings asked it in earlier boots (MISSING ... dedicatedMemorySize): memory of the GPU's own,
// none with unified memory.
- (uint64_t)dedicatedMemorySize {return 0;}
- (BOOL)isLowPower {return NO;}
- (BOOL)isRemovable {return NO;}
- (BOOL)isHeadless {return NO;}
// supportsFamily: and the other queries the runtime answers are installed from it (installAnswers); supportsFamily: also answers the target
// hardware's families (the bridge's TARGET_FAMILIES, journaled with their waived rows as F lines). No legacy feature set is claimed: the
// base implementation reads Apple tables this device does not have.
- (BOOL)supportsFeatureSet:(MTLFeatureSet)set {
 // metal19: in nb_legacy_feature_sets' processes, the iOS sets (MTLFeatureSet_iOS_GPUFamily1_v1 = 0 .. iOS_GPUFamily5_v1 = 16)
 // by their family; macOS and tvOS sets (10000+, 30000+) stay NO.
 static const uint8_t family[17]={1,2,1,2,3,1,2,3,1,2,3,4,1,2,3,4,5};
 if(!nb_legacy_feature_sets() || (NSUInteger)set>=sizeof family)return NO;
 return [(id<MTLDevice>)self supportsFamily:(MTLGPUFamily)(MTLGPUFamilyApple1+family[(NSUInteger)set]-1)];
}
// The original discovery (_MTLAddDevice) runs these four on every device it registers. The target's own versions fill the base class's limits
// and feature tables from a hardware profile (`featureProfile`, `indirectArgumentBufferCapabilities`, a table of Apple GPUs) that this device
// has not got: running them would claim an Apple GPU's capabilities. They are empty here, so a limit or feature the runtime measured is answered
// by this file's own answers (installAnswers) and any other stays the base class's neutral 0/NO. Nothing is claimed that nothing measured.
- (void)initLimits {}
- (void)initFeatureQueries {}
- (void)initGPUFamilySupport {}
- (void)initWorkarounds {}
- (NSString *)productName {return gName;}
- (NSString *)vendorName {char name[64]={};nmb_device_vendor_name(gDevice,name,sizeof name);return [NSString stringWithUTF8String:name];}
- (MTLSize)maxThreadsPerThreadgroup {
 uint64_t s[3]={};if(!nmb_device_max_threads_per_threadgroup(gDevice,s))NBLOG(@"native-metal: maxThreadsPerThreadgroup: %@",lastError());
 return MTLSizeMake(s[0],s[1],s[2]);
}
- (NSMethodSignature *)methodSignatureForSelector:(SEL)selector {
 NSMethodSignature *signature=[super methodSignatureForSelector:selector];
 return signature?signature:missingSignature();
}
- (void)forwardInvocation:(NSInvocation *)invocation {
 if(strictProcess())[super forwardInvocation:invocation];else answerMissing("NativeBridgeMetalDevice",invocation);
}
- (void)doesNotRecognizeSelector:(SEL)selector {
 if(gMissing)gMissing("NativeBridgeMetalDevice",sel_getName(selector));
 noteProblem([NSString stringWithFormat:@"missing device %s",sel_getName(selector)]);
 [super doesNotRecognizeSelector:selector];
}
- (id<MTLEvent>)newEvent {
 NmbEvent *handle=nmb_event_new(gDevice,false);if(!handle)return nil;
 NBEvent *event=[NBEvent new];event.handle=handle;return (id<MTLEvent>)event;
}
- (id<MTLSharedEvent>)newSharedEvent {
 NmbEvent *handle=nmb_event_new(gDevice,true);if(!handle)return nil;
 NBSharedEvent *event=[NBSharedEvent new];event.handle=handle;return (id<MTLSharedEvent>)event;
}
- (id<MTLFence>)newFence {
 NmbFence *handle=nmb_fence_new(gDevice);if(!handle)return nil;
 NBFence *fence=[NBFence new];fence.handle=handle;return (id<MTLFence>)fence;
}
- (id<MTLCommandQueue>)newCommandQueue {
 NmbQueue *handle=nmb_queue_new(gDevice);if(!handle)return nil;
 NBQueue *queue=[NBQueue new];queue.handle=handle;return (id<MTLCommandQueue>)queue;
}
- (id<MTLHeap>)newHeapWithDescriptor:(MTLHeapDescriptor *)d {
 if(!d)return nil;
 NmbHeap *handle=nmb_heap_new(gDevice,d.type,d.size,(uint64_t)d.resourceOptions);
 if(!handle){NBLOG(@"native-metal: heap refused: %@",lastError());return nil;}
 NBHeap *heap=[NBHeap new];heap.handle=handle;heap.options=d.resourceOptions;heap.heapType=d.type;return (id<MTLHeap>)heap;
}
- (id)newResourceGroupFromResources:(const id __unsafe_unretained [])resources count:(NSUInteger)count {
 NBResourceGroup *group=[NBResourceGroup new];
 NSMutableArray *held=[NSMutableArray arrayWithCapacity:count];
 for(NSUInteger i=0;i<count;i++)if(resources[i])[held addObject:resources[i]];
 group.resources=held;return group;
}
// SweetMetal2: a texture over raw memory, and the layout object for such memory (MTLTextureLayout SPI), in one linear layout of
// our choosing that both answer alike: rows of the runtime's required linear pitch, level 0 of a 2D texture, page-aligned
// memory (it is imported, not copied). Clients ask the layout for size and alignment, allocate, then wrap the memory
// (RenderBox's drawables; without these: "RBDisplayList: no drawable" and blank widgets). A caller that never asked
// gets the pitch its length implies where the required one does not fit.
- (id<MTLTexture>)newTextureWithBytesNoCopy:(void *)bytes length:(NSUInteger)length descriptor:(MTLTextureDescriptor *)d deallocator:(void (^)(void *,NSUInteger))deallocator {
 const size_t page=(size_t)getpagesize();
 if(!bytes || !d || !length || ((uintptr_t)bytes&(page-1)) || d.textureType!=MTLTextureType2D || d.mipmapLevelCount>1 || d.arrayLength>1 || d.sampleCount>1){
  NBLOG(@"native-metal: newTextureWithBytesNoCopy refused (%p %lu type %lu levels %lu)",bytes,(unsigned long)length,(unsigned long)d.textureType,(unsigned long)d.mipmapLevelCount);
  return nil;
 }
 uint32_t bw=0,bh=0,bb=0;
 if(sweetBlock(d.pixelFormat,&bw,&bh,&bb)) {
  /* compressed: no linear texture of it exists, so a texture of its own, filled from the caller's blocks (packed rows) */
  const NSUInteger row=(d.width+bw-1)/bw*bb,rows=(d.height+bh-1)/bh;
  if(row*rows>length){NBLOG(@"native-metal: newTextureWithBytesNoCopy: %lux%lu fmt %lu needs %lu bytes, has %lu",(unsigned long)d.width,(unsigned long)d.height,(unsigned long)d.pixelFormat,(unsigned long)(row*rows),(unsigned long)length);return nil;}
  MTLTextureDescriptor *own=[d copy];
  own.storageMode=MTLStorageModeShared;
  id<MTLTexture> texture=[(id<MTLDevice>)self newTextureWithDescriptor:own];
  if(!texture)return nil;
  [texture replaceRegion:MTLRegionMake2D(0,0,d.width,d.height) mipmapLevel:0 withBytes:bytes bytesPerRow:row];
  SweetMemoryOwner *owner=[SweetMemoryOwner new];owner.deallocator=deallocator;owner.bytes=bytes;owner.length=length;
  objc_setAssociatedObject(texture,&sweetMemoryOwnerKey,owner,OBJC_ASSOCIATION_RETAIN);
  return texture;
 }
 uint64_t row=nmb_device_linear_bytes_per_row(gDevice,d.pixelFormat,d.width);
 if(row && row*d.height>length && length%d.height==0)row=length/d.height;
 if(!row || row*d.height>length){NBLOG(@"native-metal: newTextureWithBytesNoCopy: %lux%lu fmt %lu does not fit %lu bytes",(unsigned long)d.width,(unsigned long)d.height,(unsigned long)d.pixelFormat,(unsigned long)length);return nil;}
 id<MTLBuffer> buffer=[(id<MTLDevice>)self newBufferWithBytesNoCopy:bytes length:(length+page-1)&~(page-1) options:MTLResourceStorageModeShared deallocator:deallocator];
 if(!buffer)return nil;
 return (id<MTLTexture>)textureOnBuffer((NBBuffer *)buffer,d,0,row,false);
}
- (id)newTextureLayoutWithDescriptor:(MTLTextureDescriptor *)d isHeapOrBufferBacked:(BOOL)backed {
 (void)backed;
 if(!d || d.textureType!=MTLTextureType2D || d.mipmapLevelCount>1 || d.arrayLength>1 || d.sampleCount>1){
  NBLOG(@"native-metal: newTextureLayoutWithDescriptor refused (type %lu levels %lu)",(unsigned long)d.textureType,(unsigned long)d.mipmapLevelCount);
  return nil;
 }
 uint32_t bw=0,bh=0,bb=0;
 if(sweetBlock(d.pixelFormat,&bw,&bh,&bb))
  return [[SweetTextureLayout alloc] initWithBlocks:bw by:bh bytes:bb width:d.width height:d.height];
 const uint64_t row=nmb_device_linear_bytes_per_row(gDevice,d.pixelFormat,d.width);
 if(!row){NBLOG(@"native-metal: newTextureLayoutWithDescriptor: no linear pitch for fmt %lu: %@",(unsigned long)d.pixelFormat,lastError());return nil;}
 return [[SweetTextureLayout alloc] initWithRow:row height:d.height texel:sweetTexelBytes(d.pixelFormat)];
}
- (id<MTLCommandQueue>)newCommandQueueWithMaxCommandBufferCount:(NSUInteger)count {(void)count;return [(id<MTLDevice>)self newCommandQueue];}
- (id<MTLBuffer>)newBufferWithLength:(NSUInteger)length options:(MTLResourceOptions)options {
 NmbBuffer *handle=nmb_buffer_new(gDevice,length,options,nullptr);
 if(!handle){NBLOG(@"native-metal: buffer refused: %@",lastError());return nil;}
 NBBuffer *buffer=[NBBuffer new];buffer.handle=handle;buffer.options=options;named(buffer,false);return (id<MTLBuffer>)buffer;
}
- (id<MTLBuffer>)newBufferWithBytes:(const void *)bytes length:(NSUInteger)length options:(MTLResourceOptions)options {
 if(!bytes)return nil;
 NmbBuffer *handle=nmb_buffer_new(gDevice,length,options,bytes);
 if(!handle){NBLOG(@"native-metal: buffer refused: %@",lastError());return nil;}
 NBBuffer *buffer=[NBBuffer new];buffer.handle=handle;buffer.options=options;
 if(buffer.storageMode==MTLStorageModeShared)named(buffer,true);   // a Private one's bytes may reach it by the GPU
 return (id<MTLBuffer>)buffer;
}
- (id<MTLBuffer>)newBufferWithBytesNoCopy:(void *)pointer length:(NSUInteger)length options:(MTLResourceOptions)options deallocator:(void (^)(void *,NSUInteger))deallocator {
 // SweetMTLDriver (2026-11-14, backboardd on the Mali-G52): imported host memory must span whole 16 KiB pages
 // (minImportedHostPointerAlignment), and CA passes page-aligned pointers with lengths that are not, which the runtime
 // refused ("NotRepresentable"): the wallpaper and its blur came out black. The import covers the whole last page
 // (mapped anyway); the buffer still reports the caller's length. Whatever is still refused is copied, so the GPU
 // gets the bytes as they are now rather than no buffer at all.
 const size_t page=(size_t)getpagesize();
 NSUInteger importLength=length;
 if(pointer && !((uintptr_t)pointer&(page-1)))importLength=(length+page-1)&~(NSUInteger)(page-1);
 NmbBuffer *handle=nmb_buffer_new_no_copy(gDevice,pointer,importLength,options);
 bool copied=false;
 if(!handle){
  static std::atomic<int> told{0};
  if(told++<40)NBLOG(@"native-metal: no-copy buffer %p length %lu (import %lu) options %#lx refused: %@; copied instead",pointer,
   (unsigned long)length,(unsigned long)importLength,(unsigned long)options,lastError());
  if(!pointer || !length)return nil;
  handle=nmb_buffer_new(gDevice,length,options,pointer);
  if(!handle){NBLOG(@"native-metal: no-copy buffer: the copy was refused too: %@",lastError());return nil;}
  copied=true;
 }
 NBBuffer *buffer=[NBBuffer new];buffer.handle=handle;buffer.options=options;
 buffer.wrapped=pointer;buffer.deallocator=deallocator;
 if(!copied && importLength!=length)buffer.callerLength=length;
 return (id<MTLBuffer>)buffer;
}
- (id<MTLTexture>)newTextureWithDescriptor:(MTLTextureDescriptor *)d {
 NmbTextureDescriptor descriptor;if(!textureDescriptor(d,&descriptor,true))return nil;
 NmbTexture *handle=nmb_texture_new(gDevice,&descriptor);noteFormat((uint32_t)descriptor.format,handle!=nullptr);
 if(!handle){NBLOG(@"native-metal: texture refused: %@",lastError());return nil;}
 NBTexture *texture=[NBTexture new];texture.handle=handle;nmb_texture_describe(handle,&descriptor);texture.descriptor=descriptor;return (id<MTLTexture>)texture;
}
// The surface's pages are the texels: its mapping in this process is imported without a copy (pinned by the kernel, mapped into the GPU's
// 4 KiB context by Turnip), so every process that imports the surface renders and samples the same memory.
- (id<MTLTexture>)newTextureWithDescriptor:(MTLTextureDescriptor *)d iosurface:(IOSurfaceRef)surface plane:(NSUInteger)plane {
 if(!surface || !d || plane || IOSurfaceGetPlaneCount(surface))return nil;
 void *base=IOSurfaceGetBaseAddress(surface);const size_t page=(size_t)getpagesize(),allocation=IOSurfaceGetAllocSize(surface);
 if(!page || (page&(page-1)) || !base || ((uintptr_t)base&(page-1)) || !allocation || allocation>SIZE_MAX-(page-1))return nil;
 const size_t bytes=(allocation+page-1)&~(page-1);
 NBBuffer *buffer=surfaceBuffer(surface,base,bytes);if(!buffer)return nil;
 NBTexture *texture=textureOnBuffer(buffer,d,0,IOSurfaceGetBytesPerRow(surface),true);if(!texture)return nil;
 texture.surface=(IOSurfaceRef)CFRetain(surface);return (id<MTLTexture>)texture;
}
- (id<MTLLibrary>)newLibraryWithData:(dispatch_data_t)data error:(NSError **)error {
 const void *bytes=nullptr;size_t size=0;dispatch_data_t mapped=dispatch_data_create_map(data,&bytes,&size);
 const uint64_t libraryBegan=nowUs();
 NmbLibrary *handle=nmb_library_new(gDevice,bytes,size,false);gTimeLibrary.add(libraryBegan);
 if(!handle)return failWith<id<MTLLibrary>>(error,@"library",nil);
 NBLibrary *library=[NBLibrary new];library.handle=handle;libraryAirBytes(library,(id)mapped,bytes,size);if(error)*error=nil;return (id<MTLLibrary>)library;
}
- (id<MTLLibrary>)newLibraryWithFile:(NSString *)path error:(NSError **)error {
 NSData *bytes=path?[NSData dataWithContentsOfFile:path options:NSDataReadingMappedIfSafe error:error]:nil;if(!bytes)return nil;
 const uint64_t libraryBegan=nowUs();
 NmbLibrary *handle=nmb_library_new(gDevice,bytes.bytes,bytes.length,false);gTimeLibrary.add(libraryBegan);
 if(!handle)return failWith<id<MTLLibrary>>(error,@"library",nil);
 NBLibrary *library=[NBLibrary new];library.handle=handle;libraryAirBytes(library,bytes,bytes.bytes,bytes.length);if(error)*error=nil;return (id<MTLLibrary>)library;
}
- (id<MTLLibrary>)newLibraryWithURL:(NSURL *)url error:(NSError **)error {
 if(!url.isFileURL){if(error)*error=nbError(@"a file URL is required");return nil;}
 return [(id<MTLDevice>)self newLibraryWithFile:url.path error:error];
}
- (id<MTLLibrary>)newDefaultLibraryWithBundle:(NSBundle *)bundle error:(NSError **)error {
 NSURL *url=[bundle URLForResource:@"default" withExtension:@"metallib"];
 if(!url){if(error)*error=nbError(@"the bundle has no default.metallib");return nil;}
 return [(id<MTLDevice>)self newLibraryWithURL:url error:error];
}
- (id<MTLLibrary>)newDefaultLibrary {return [(id<MTLDevice>)self newDefaultLibraryWithBundle:[NSBundle mainBundle] error:nil];}
- (id<MTLComputePipelineState>)newComputePipelineStateWithFunction:(id<MTLFunction>)function error:(NSError **)error {
 return [(id<MTLDevice>)self newComputePipelineStateWithFunction:function options:MTLPipelineOptionNone reflection:nil error:error];
}
- (id<MTLComputePipelineState>)newComputePipelineStateWithFunction:(id<MTLFunction>)function options:(MTLPipelineOption)options
                                                         reflection:(MTLAutoreleasedComputePipelineReflection *)reflection error:(NSError **)error {
 if(reflection)*reflection=nil;
 if(![(id)function isKindOfClass:[NBFunction class]] || ![(NBFunction *)function handle]){if(error)*error=nbError(@"foreign function");return nil;}
 const NmbPipelineOptions creation={(uint64_t)options,nullptr,0};
 const uint64_t pipelineBegan=nowUs();
 NmbComputePipeline *handle=nmb_compute_pipeline_new_with_options(gDevice,[(NBFunction *)function handle],&creation);gTimePipeline.add(pipelineBegan);
 if(!handle)return failWith<id<MTLComputePipelineState>>(error,@"compute pipeline",nil);
 if(reflection && wantsReflection(options)){NmbComputePipelineDescriptor p={};p.function=[(NBFunction *)function handle];*reflection=computeReflection(&p);}
 NBComputePipeline *state=[NBComputePipeline new];state.handle=handle;gPipelines++;if(error)*error=nil;return (id<MTLComputePipelineState>)state;
}
- (id<MTLComputePipelineState>)newComputePipelineStateWithDescriptor:(MTLComputePipelineDescriptor *)d options:(MTLPipelineOption)options
                                                       reflection:(MTLAutoreleasedComputePipelineReflection *)reflection error:(NSError **)error {
 if(reflection)*reflection=nil;
 NmbComputePipelineDescriptor p={};if(!computeDescriptor(d,&p,error))return nil;
 std::vector<NmbBinaryArchive *> archives;
 if(!pipelineArchives(d.binaryArchives,archives,error))return nil;
 const NmbPipelineOptions creation={(uint64_t)options,archives.data(),archives.size()};
 const uint64_t pipelineBegan=nowUs();
 NmbComputePipeline *handle=nmb_compute_pipeline_new_with_descriptor(gDevice,&p,&creation);gTimePipeline.add(pipelineBegan);
 if(!handle)return failWith<id<MTLComputePipelineState>>(error,@"compute pipeline",nil);
 if(reflection && wantsReflection(options))*reflection=computeReflection(&p);
 NBComputePipeline *state=[NBComputePipeline new];state.handle=handle;state.label=d.label;gPipelines++;
 if(error)*error=nil;return (id<MTLComputePipelineState>)state;
}
- (id<MTLRenderPipelineState>)newRenderPipelineStateWithDescriptor:(MTLRenderPipelineDescriptor *)d error:(NSError **)error {
 return [(id<MTLDevice>)self newRenderPipelineStateWithDescriptor:d options:MTLPipelineOptionNone reflection:nil error:error];
}
- (id<MTLRenderPipelineState>)newRenderPipelineStateWithDescriptor:(MTLRenderPipelineDescriptor *)d options:(MTLPipelineOption)options
                                                        reflection:(MTLAutoreleasedRenderPipelineReflection *)reflection error:(NSError **)error {
 if(reflection)*reflection=nil;
 auto *p=new NmbRenderPipelineDescriptor();
 if(!renderDescriptor(d,p,error)){delete p;return nil;}
 std::vector<NmbBinaryArchive *> archives;
 if(!pipelineArchives(d.binaryArchives,archives,error)){delete p;return nil;}
 const NmbPipelineOptions creation={(uint64_t)options,archives.data(),archives.size()};
 const uint64_t pipelineBegan=nowUs();const NBCost costBegan=NBCost::now();
 NmbRenderPipeline *handle=nmb_render_pipeline_new_with_options(gDevice,p,&creation);gTimePipeline.add(pipelineBegan);
 if(handle && reflection && wantsReflection(options))*reflection=renderReflection(p);
 delete p;
 journalRenderPipeline(d,pipelineBegan,handle?nullptr:nmb_last_error(),gJournalPath.empty()?std::string():NBCost::now().since(costBegan));
 if(!handle)return failWith<id<MTLRenderPipelineState>>(error,@"render pipeline",nil);
 NBRenderPipeline *state=[NBRenderPipeline new];state.handle=handle;state.label=d.label;gPipelines++;if(error)*error=nil;return (id<MTLRenderPipelineState>)state;
}
- (id<MTLBinaryArchive>)newBinaryArchiveWithDescriptor:(MTLBinaryArchiveDescriptor *)d error:(NSError **)error {
 if(d.url && !d.url.isFileURL){if(error)*error=nbError(@"a file URL is required");return nil;}
 NmbBinaryArchive *handle=nmb_binary_archive_new(gDevice,d.url?d.url.fileSystemRepresentation:nullptr);
 if(!handle)return failWith<id<MTLBinaryArchive>>(error,@"binary archive",nil);
 NBBinaryArchive *archive=[NBBinaryArchive new];archive.handle=handle;if(error)*error=nil;return (id<MTLBinaryArchive>)archive;
}
- (NSUInteger)requiredLinearTextureBytesPerRowForDescriptor:(MTLTextureDescriptor *)d {
 const uint64_t row=nmb_device_linear_bytes_per_row(gDevice,d.pixelFormat,d.width);
 if(!row)NBLOG(@"native-metal: requiredLinearTextureBytesPerRow: %@",lastError());
 return row;
}
- (id<MTLSamplerState>)newSamplerStateWithDescriptor:(MTLSamplerDescriptor *)d {
 NmbSamplerDescriptor s={(uint64_t)d.minFilter,(uint64_t)d.magFilter,(uint64_t)d.mipFilter,(uint64_t)d.sAddressMode,(uint64_t)d.tAddressMode,(uint64_t)d.rAddressMode,
     (uint64_t)d.borderColor,(uint64_t)d.normalizedCoordinates,d.maxAnisotropy,(uint64_t)d.compareFunction,(uint64_t)d.lodAverage,d.lodMinClamp,d.lodMaxClamp,(uint64_t)d.supportArgumentBuffers};
 NmbSampler *handle=nmb_sampler_new(gDevice,&s);
 if(!handle){NBLOG(@"native-metal: sampler refused: %@",lastError());return nil;}
 NBSampler *sampler=[NBSampler new];sampler.handle=handle;sampler.descriptor=s;sampler.label=d.label;return (id<MTLSamplerState>)sampler;
}
- (id<MTLDepthStencilState>)newDepthStencilStateWithDescriptor:(MTLDepthStencilDescriptor *)d {
 auto face=[](MTLStencilDescriptor *s)->NmbStencil {
  return {(uint64_t)s.stencilCompareFunction,(uint64_t)s.stencilFailureOperation,(uint64_t)s.depthFailureOperation,(uint64_t)s.depthStencilPassOperation,s.readMask,s.writeMask};
 };
 NmbDepthStencilDescriptor s={(uint64_t)d.depthCompareFunction,(uint64_t)d.depthWriteEnabled,face(d.frontFaceStencil),face(d.backFaceStencil)};
 NmbDepthStencil *handle=nmb_depth_stencil_new(gDevice,&s);
 if(!handle){NBLOG(@"native-metal: depth/stencil state refused: %@",lastError());return nil;}
 NBDepthStencil *state=[NBDepthStencil new];state.handle=handle;return (id<MTLDepthStencilState>)state;
}
// metal14 (fetchult62): the asynchronous forms. Without them _MTLDevice's own ran (made for Apple's GPUs), and AegirPoster drew with
// pipelines that were not this driver's ("command buffer refused: foreign render pipeline", 52 of its 54 launches). Made on a queue
// of their own as Metal does, so the caller's thread (an extension's main thread, which has 5 s to check in) goes on meanwhile.
static dispatch_queue_t pipelineQueue() {
 static dispatch_queue_t queue;static dispatch_once_t once;
 dispatch_once(&once,^{queue=dispatch_queue_create("sweet.metal.pipelines",
   dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_CONCURRENT,QOS_CLASS_USER_INITIATED,0));});
 return queue;
}
- (void)newRenderPipelineStateWithDescriptor:(MTLRenderPipelineDescriptor *)d completionHandler:(MTLNewRenderPipelineStateCompletionHandler)handler {
 MTLRenderPipelineDescriptor *copy=[d copy];id device=self;
 dispatch_async(pipelineQueue(),^{
  NSError *error=nil;id<MTLRenderPipelineState> state=[(id<MTLDevice>)device newRenderPipelineStateWithDescriptor:copy error:&error];
  if(handler)handler(state,error);
 });
}
- (void)newRenderPipelineStateWithDescriptor:(MTLRenderPipelineDescriptor *)d options:(MTLPipelineOption)options
                           completionHandler:(MTLNewRenderPipelineStateWithReflectionCompletionHandler)handler {
 MTLRenderPipelineDescriptor *copy=[d copy];id device=self;
 dispatch_async(pipelineQueue(),^{
  NSError *error=nil;MTLRenderPipelineReflection *reflection=nil;
  id<MTLRenderPipelineState> state=[(id<MTLDevice>)device newRenderPipelineStateWithDescriptor:copy options:options reflection:&reflection error:&error];
  if(handler)handler(state,reflection,error);
 });
}
- (void)newComputePipelineStateWithFunction:(id<MTLFunction>)function completionHandler:(MTLNewComputePipelineStateCompletionHandler)handler {
 id device=self;
 dispatch_async(pipelineQueue(),^{
  NSError *error=nil;id<MTLComputePipelineState> state=[(id<MTLDevice>)device newComputePipelineStateWithFunction:function error:&error];
  if(handler)handler(state,error);
 });
}
- (void)newComputePipelineStateWithFunction:(id<MTLFunction>)function options:(MTLPipelineOption)options
                          completionHandler:(MTLNewComputePipelineStateWithReflectionCompletionHandler)handler {
 id device=self;
 dispatch_async(pipelineQueue(),^{
  NSError *error=nil;MTLComputePipelineReflection *reflection=nil;
  id<MTLComputePipelineState> state=[(id<MTLDevice>)device newComputePipelineStateWithFunction:function options:options reflection:&reflection error:&error];
  if(handler)handler(state,reflection,error);
 });
}
- (void)newComputePipelineStateWithDescriptor:(MTLComputePipelineDescriptor *)d options:(MTLPipelineOption)options
                            completionHandler:(MTLNewComputePipelineStateWithReflectionCompletionHandler)handler {
 MTLComputePipelineDescriptor *copy=[d copy];id device=self;
 dispatch_async(pipelineQueue(),^{
  NSError *error=nil;MTLComputePipelineReflection *reflection=nil;
  id<MTLComputePipelineState> state=[(id<MTLDevice>)device newComputePipelineStateWithDescriptor:copy options:options reflection:&reflection error:&error];
  if(handler)handler(state,reflection,error);
 });
}
@end

// metal50: the calls of Metal that 3D programs make besides those above, in categories of the classes above.
#include "NativeBridgeMetalMore.inc"

// The device queries the runtime answers (nmb_device_answer_selector), as methods of the device class. One without an argument is read once
// and installed only where the device has an answer of its own; one with an argument asks the runtime each call, and a refusal answers 0/NO
// with the reason logged.
static std::unordered_map<SEL,uint64_t> gAnswers;
// metal6 (2026-12-01): which device queries a process asks, each the first time, with the answer it got, into
// /var/tmp/sweetmtl2-asks.<process>.log (whether QuartzCore reads supportsMemorylessRenderTargets, which families...).
static std::unordered_map<SEL,size_t> gAnswerSlot;
static std::atomic<bool> gAnswerAsked[256];
static void noteAsk(SEL cmd,bool withArg,NSUInteger arg,uint64_t value) {
 char path[300],line[300];
 snprintf(path,sizeof(path),"/var/tmp/sweetmtl2-asks.%s.log",getprogname());
 int n=withArg?snprintf(line,sizeof(line),"%s(%lu) = %llu\n",sel_getName(cmd),(unsigned long)arg,(unsigned long long)value)
              :snprintf(line,sizeof(line),"%s = %llu\n",sel_getName(cmd),(unsigned long long)value);
 if(FILE *f=fopen(path,"a")){fwrite(line,1,(size_t)n,f);fclose(f);}
}
static uint64_t readAnswer(SEL cmd) {
 uint64_t value=gAnswers.at(cmd);
 size_t slot=gAnswerSlot.at(cmd);
 if(slot<256&&!gAnswerAsked[slot].exchange(true))noteAsk(cmd,false,0,value);
 return value;
}
static NSUInteger countAnswer(id,SEL cmd) {return (NSUInteger)readAnswer(cmd);}
static BOOL flagAnswer(id,SEL cmd) {return readAnswer(cmd)!=0;}
// 2026-11-25: Metal asks these for every texture it makes (MTLPixelFormatGetInfoForDevice,
// MTLGetTextureLevelInfoForDeviceWithOptions -> supportsFamily:, pixel format queries), and the runtime rebuilt its
// family audit and format table for each: ~20% of backboardd's user time while animating. The device's answers never
// change, so each (selector, argument) is asked once and kept, refusals (0) included.
struct AnswerKey {SEL sel;NSUInteger arg;bool operator==(const AnswerKey &o) const {return sel==o.sel && arg==o.arg;}};
struct AnswerKeyHash {size_t operator()(const AnswerKey &k) const {return std::hash<const void *>()((const void *)k.sel)^(k.arg*0x9e3779b97f4a7c15ull);}};
static std::unordered_map<AnswerKey,uint64_t,AnswerKeyHash> gArgAnswers;
static std::mutex gArgAnswerLock;
static uint64_t askAnswer(SEL cmd,NSUInteger arg) {
 {
  std::lock_guard<std::mutex> lock(gArgAnswerLock);
  auto it=gArgAnswers.find(AnswerKey{cmd,arg});
  if(it!=gArgAnswers.end())return it->second;
 }
 uint64_t value=0;
 if(!nmb_device_answer(gDevice,sel_getName(cmd),arg,&value)){NBLOG(@"native-metal: %s(%lu): %@",sel_getName(cmd),(unsigned long)arg,lastError());value=0;}
 noteAsk(cmd,true,arg,value);
 std::lock_guard<std::mutex> lock(gArgAnswerLock);
 gArgAnswers[AnswerKey{cmd,arg}]=value;
 return value;
}
static NSUInteger countArgAnswer(id,SEL cmd,NSUInteger arg) {return (NSUInteger)askAnswer(cmd,arg);}
static BOOL flagArgAnswer(id,SEL cmd,NSUInteger arg) {return askAnswer(cmd,arg)!=0;}
/*
 * metal13 (2026-12-04): XR10 for the processes that need it, never for the render server. fetchult60: AegirPoster (the
 * Astronomy wallpaper, M4) got its Metal device (metal.allow) and then died 13 times with 'CAMetalLayerInvalid',
 * 'unsupported extended range format': its CAMetalLayer asks for an XR10 pixel format and CoreAnimation refuses it
 * where the device says supportsExtendedXR10Formats = NO. metal2vulkan makes XR10 textures; only backboardd must not
 * see them offered (its framebuffer would become XR, which the display cannot show, int-089). /var/sweet/xr10.allow
 * (one process name a line) replaces the default list, AegirPoster.
 * metal15: and PridePosterExtension (the Pride wallpapers, the only poster with Metal shaders of its own: the user saw
 * every wallpaper but those two; it was not in metal.allow, so no device). Its formats are held as AegirPoster's.
 */
static bool xr10Allowed() {
 const char *me=getprogname();
 if(!me || !strncmp(me,"backboardd",10))return false;
 FILE *f=fopen("/var/sweet/xr10.allow","r");
 if(!f)return !strcmp(me,"AegirPoster") || !strcmp(me,"PridePosterExtension");
 char line[128];bool yes=false;
 while(!yes && fgets(line,sizeof line,f)){line[strcspn(line,"\r\n")]=0;yes=line[0] && !strcmp(line,me);}
 fclose(f);
 return yes;
}
static void installAnswers(Class cls) {
 uint32_t kind=0;
 for(size_t i=0;const char *name=nmb_device_answer_selector(i,&kind);i++) {
  SEL sel=sel_registerName(name);uint64_t value=0;
  switch(kind) {
  case NMB_ANSWER_COUNT: case NMB_ANSWER_FLAG:
   if(!nmb_device_answer(gDevice,name,0,&value)){NBLOG(@"native-metal: no device answer: %@",lastError());continue;}
   // Extended-range 10-bit (XR10) framebuffers are withheld: this display chain presents 8-bit BGRX scanout only. The render server picks its
   // wide-gamut 64-bit (and Apple-compressed) framebuffer when a device offers them, and the display driver could not show it (int-089: the
   // swap's surface was '&w4a', 8 bytes per pixel, and every swap was refused).
   if(!strcmp(name,"supportsExtendedXR10Formats") && !xr10Allowed())value=0;   // metal13: AegirPoster may have them
   // metal6: SWEET_NO_MEMORYLESS (SweetMTLDriver's abtest phase "nomemless"): no memoryless render targets, so a client that
   // asks may keep its scratch layers in memory or do without them (QuartzCore pairs every target with a memoryless one).
   if(!strcmp(name,"supportsMemorylessRenderTargets")&&getenv("SWEET_NO_MEMORYLESS"))value=0;
   gAnswerSlot[sel]=gAnswers.size();
   gAnswers[sel]=value;
   class_addMethod(cls,sel,kind==NMB_ANSWER_COUNT?(IMP)countAnswer:(IMP)flagAnswer,kind==NMB_ANSWER_COUNT?"Q16@0:8":"B16@0:8");
   break;
  case NMB_ANSWER_COUNT_ARG: class_addMethod(cls,sel,(IMP)countArgAnswer,"Q24@0:8Q16");break;
  case NMB_ANSWER_FLAG_ARG: class_addMethod(cls,sel,(IMP)flagArgAnswer,"B24@0:8Q16");break;
  }
 }
}

extern "C" id native_bridge_metal_open(const char *loader,const char *cache,uint64_t registryID,void (*missing)(const char *,const char *)) {
 if(gDeviceObject)return gDeviceObject;
 gMissing=missing;gInFlight=[NSMutableSet set];
 gDevice=nmb_device_open(loader,cache);
 if(!gDevice){NBLOG(@"native-metal: device refused: %s",nmb_last_error());return nil;}
 if(cache){gJournalPath=std::string(cache)+"/pipelines.log";gJournalBegan=nowUs();}
 char name[128]={};nmb_device_name(gDevice,name,sizeof name);gName=[NSString stringWithUTF8String:name];gRegistryID=registryID;
 // The target families supportsFamily: answers true, with the rows of Apple's tables the device does not meet in them (nmb_device_family_waivers).
 {char waived[4096]={};nmb_device_family_waivers(gDevice,waived,sizeof waived);
  for(char *line=waived,*next;*line;line=next){next=strchr(line,'\n');if(next)*next++=0;else next=line+strlen(line);journal(std::string("F ")+line);}}
 Class base=objc_getClass("_MTLDevice");
#if !TARGET_OS_IPHONE
 // Host instrument: on NSObject every selector a client sends that this file lacks reaches the missing hook, instead of the host's
 // own _MTLDevice implementation.
 if(getenv("NMB_DEVICE_BASE_NSOBJECT"))base=[NSObject class];
#endif
#if TARGET_OS_IPHONE
 // The dynamic subclass adds no instance variables, so any base size works (iPadOS 17.7.11: 536 bytes).
 if(!base){NBLOG(@"native-metal: no _MTLDevice");return nil;}
 NBLOG(@"native-metal: _MTLDevice is %zu bytes",class_getInstanceSize(base));
#endif
 if(!base)base=[NSObject class];
 Class cls=objc_allocateClassPair(base,"NativeBridgeMetalDevice",0);if(!cls)return nil;
 unsigned count=0;Method *methods=class_copyMethodList([NBDeviceMethods class],&count);
 for(unsigned i=0;i<count;i++)class_addMethod(cls,method_getName(methods[i]),method_getImplementation(methods[i]),method_getTypeEncoding(methods[i]));
 free(methods);installAnswers(cls);class_addProtocol(cls,@protocol(MTLDevice));
 // The original registration (_MTLAddDevice) asserts that a plugin's device conforms to Metal's private device protocol as well; the target's own
 // drivers get it from their IOGPU base class. Conformance only answers conformsToProtocol:, the methods are still looked up one by one.
 if(Protocol *spi=objc_getProtocol("MTLDeviceSPI"))class_addProtocol(cls,spi);
 // SweetMetal2: Metal checks textures against its private implementation protocol too, and NSLogs "texture is not a
 // MTLTextureImplementation." on every miss (~600 lines/s from backboardd while scrolling).
 {Protocol *tp=objc_getProtocol("MTLTextureImplementation");if(tp)class_addProtocol([NBTexture class],tp);
  NBLOG(@"native-metal: MTLTextureImplementation %s",tp?([NBTexture conformsToProtocol:tp]?"adopted":"not adopted"):"missing");}
 // metal14: functions, the same way (Metal's descriptor setters check MTLFunction and NSLog every miss)
 class_addProtocol([NBFunction class],@protocol(MTLFunction));
 objc_registerClassPair(cls);
 gDeviceObject=[cls new];
 return gDeviceObject;
}

// Bare AIR bitcode (no metallib wrapper), which Metal itself refuses: for the bridge's own fixtures only.
extern "C" id native_bridge_metal_library_with_air(const void *bytes,size_t length) {
 NmbLibrary *handle=gDevice?nmb_library_new(gDevice,bytes,length,true):nullptr;if(!handle)return nil;
 NBLibrary *library=[NBLibrary new];library.handle=handle;return library;
}
extern "C" bool native_bridge_metal_shader_cache_stats(NmbShaderCacheStats *out) {
 return gDevice && nmb_device_shader_cache_stats(gDevice,out);
}
extern "C" bool native_bridge_metal_work_stats(uint64_t out[10]) {
 return gDevice && nmb_device_work_stats(gDevice,out);
}

extern "C" size_t native_bridge_metal_status(char *out,size_t size) {
 std::lock_guard<std::mutex> lock(gProblemLock);
 return (size_t)snprintf(out,size,"c%llu/%llu d%llu p%llu x%llu R%llu D%llu F%llu M%llu C%llu B%llu %s | %s",(unsigned long long)gCommits.load(),(unsigned long long)gCommitFailures.load(),(unsigned long long)gCompleted.load(),
  (unsigned long long)gPipelines.load(),(unsigned long long)gProblems.load(),(unsigned long long)gPasses.load(),(unsigned long long)gDraws.load(),(unsigned long long)gFullScreenPasses.load(),(unsigned long long)(gBiggestPass.load()>>10),(unsigned long long)gDispatches.load(),(unsigned long long)gBlits.load(),gLastProblems[0],gLastProblems[1]);
}

static size_t native_bridge_metal_formats_locked(char *out,size_t size) {
 int n=snprintf(out,size,"tex x%llu f",(unsigned long long)gTextureRefusals.load());
 for(unsigned i=0;i<gFormatCount && n>0 && (size_t)n<size;i++)n+=snprintf(out+n,size-(size_t)n,"%u ",gFormats[i]);
 return n>0?(size_t)n:0;
}
// The benchmark's rows (native_bridge_metal_benchmark), kept for the telemetry table.
static std::mutex gBenchLock;
static char gBench[4][96];
static std::atomic<unsigned> gBenchRuns;
extern "C" size_t native_bridge_metal_benchmark(id device,const char *metallib,unsigned pairs,char *out,size_t size) {
 auto now=[]{return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);};
 // the first run fills rows 0-1 (Y, Y1), a later one rows 2-3 (Z, Z1), so a busy and an idle run are both kept
 const unsigned base=gBenchRuns++?2u:0u;
 auto put=[&](unsigned row,const char *format,auto... args){std::lock_guard<std::mutex> lock(gBenchLock);snprintf(gBench[base+row],sizeof gBench[base+row],format,args...);
  if(base)gBench[base+row][0]='Z';};
 // compute: a dependent integer chain (no memory), 100M steps
 uint64_t t=now(),x=0x9e3779b97f4a7c15ull;
 for(uint32_t i=0;i<100000000u;i++){x^=x<<13;x^=x>>7;x^=x<<17;}
 const uint64_t computeUs=(now()-t)/1000;
 // first touch: 32 MiB of fresh anonymous memory (the tablet's free memory is small), one store per 4 KiB page (the kernel's fault and zero-fill), then four memsets of it
 const size_t bytes=32u<<20;
 uint64_t faultUs=0,fillUs=0,shaUs=0;
 void *m=mmap(nullptr,bytes,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON,-1,0);
 if(m!=MAP_FAILED) {
  volatile uint8_t *b=(volatile uint8_t *)m;
  t=now();for(size_t at=0;at<bytes;at+=4096)b[at]=1;faultUs=(now()-t)/1000;
  t=now();for(int k=0;k<4;k++)memset(m,k,bytes);fillUs=(now()-t)/1000;
  unsigned char digest[CC_SHA256_DIGEST_LENGTH];
  t=now();CC_SHA256(m,(CC_LONG)(16u<<20),digest);shaUs=(now()-t)/1000;
  x^=digest[0];
  munmap(m,bytes);
 }
 put(0,"Y cpu=%llums(100M) fault=%lluus/32MiB=%lluns/pg fill=%lluMB/s sha=%lluMB/s %llx",(unsigned long long)(computeUs/1000),
  (unsigned long long)faultUs,(unsigned long long)(faultUs*1000/8192),(unsigned long long)(fillUs?4ull*32*1000000/fillUs:0),
  (unsigned long long)(shaUs?16ull*1000000/shaUs:0),(unsigned long long)(x&0xf));
 // pipelines: the host tool's pairs, in its order
 uint64_t made=0,refused=0,createUs=0,createMax=0,drawUs=0,drawMax=0,libraryUs=0;
 @autoreleasepool {
  id<MTLDevice> dev=(id<MTLDevice>)device;NSError *error=nil;
  t=now();
  id<MTLLibrary> qc=metallib?[dev newLibraryWithURL:[NSURL fileURLWithPath:@(metallib)] error:&error]:nil;
  libraryUs=(now()-t)/1000;
  if(qc) {
   NSArray<NSString *> *names=qc.functionNames;
   id<MTLCommandQueue> queue=[dev newCommandQueue];
   MTLTextureDescriptor *td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:64 height:64 mipmapped:NO];
   td.usage=MTLTextureUsageRenderTarget;
   id<MTLTexture> target=[dev newTextureWithDescriptor:td];
   id<MTLBuffer> zeros=[dev newBufferWithLength:65536 options:MTLResourceStorageModeShared];
   unsigned n=0;
   for(NSString *name in names) {
    if(n>=pairs)break;
    id<MTLFunction> f=[qc newFunctionWithName:name];
    if(f.functionType!=MTLFunctionTypeVertex)continue;
    NSString *fragmentName=[name stringByReplacingOccurrencesOfString:@"_vert_" withString:@"_frag_"];
    if([fragmentName isEqualToString:name] || ![names containsObject:fragmentName])continue;
    ++n;
    MTLRenderPipelineDescriptor *d=[MTLRenderPipelineDescriptor new];
    d.vertexFunction=f;d.fragmentFunction=[qc newFunctionWithName:fragmentName];
    d.colorAttachments[0].pixelFormat=MTLPixelFormatBGRA8Unorm;
    t=now();
    id<MTLRenderPipelineState> state=[dev newRenderPipelineStateWithDescriptor:d error:&error];
    const uint64_t took=(now()-t)/1000;
    if(!state){++refused;continue;}
    ++made;createUs+=took;createMax=std::max(createMax,took);
    t=now();
    MTLRenderPassDescriptor *pass=[MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture=target;pass.colorAttachments[0].loadAction=MTLLoadActionClear;pass.colorAttachments[0].storeAction=MTLStoreActionStore;
    id<MTLCommandBuffer> commands=[queue commandBuffer];
    id<MTLRenderCommandEncoder> encoder=[commands renderCommandEncoderWithDescriptor:pass];
    [encoder setRenderPipelineState:state];
    for(NSUInteger i=0;i<8;++i){[encoder setVertexBuffer:zeros offset:0 atIndex:i];[encoder setFragmentBuffer:zeros offset:0 atIndex:i];}
    [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [encoder endEncoding];[commands commit];[commands waitUntilCompleted];
    const uint64_t drew=(now()-t)/1000;
    drawUs+=drew;drawMax=std::max(drawMax,drew);
   }
  }
 }
 put(1,"Y1 qc lib=%llums made=%llu refused=%llu create=%llums max=%llums draw=%llums max=%llums",(unsigned long long)(libraryUs/1000),
  (unsigned long long)made,(unsigned long long)refused,(unsigned long long)(createUs/1000),(unsigned long long)(createMax/1000),
  (unsigned long long)(drawUs/1000),(unsigned long long)(drawMax/1000));
 size_t at=0;
 if(out && size) {
  std::lock_guard<std::mutex> lock(gBenchLock);
  out[0]=0;for(unsigned r=base;r<base+2;r++)at+=(size_t)snprintf(out+at,size>at?size-at:0,"%s\n",gBench[r]);
 }
 return at;
}
// The telemetry table the plugin streams to the kernel's log: newline-separated rows of at most 90 characters.
extern "C" size_t native_bridge_metal_telemetry(char *out,size_t size) {
 size_t at=0;out[0]=0;
 auto row=[&](const char *format,auto... args){
  char text[200];int n=snprintf(text,sizeof text,format,args...);if(n<=0)return;if(n>90)n=90;
  if(at+(size_t)n+2>=size)return;memcpy(out+at,text,(size_t)n);at+=(size_t)n;out[at++]='\n';out[at]=0;};
 auto ms=[](uint64_t us){return (unsigned long long)(us/1000);};
 {std::lock_guard<std::mutex> lock(gBenchLock);for(unsigned r=0;r<4;r++)if(gBench[r][0])row("%.90s",gBench[r]);}
 row("S c%llu/%llu d%llu p%llu x%llu R%llu D%llu F%llu M%lluk C%llu B%llu",(unsigned long long)gCommits.load(),(unsigned long long)gCommitFailures.load(),
  (unsigned long long)gCompleted.load(),(unsigned long long)gPipelines.load(),(unsigned long long)gProblems.load(),(unsigned long long)gPasses.load(),
  (unsigned long long)gDraws.load(),(unsigned long long)gFullScreenPasses.load(),(unsigned long long)(gBiggestPass.load()>>10),
  (unsigned long long)gDispatches.load(),(unsigned long long)gBlits.load());
 row("T pipeline n=%llu total=%llums max=%llums",(unsigned long long)gTimePipeline.count.load(),ms(gTimePipeline.total.load()),ms(gTimePipeline.slowest.load()));
 row("T library n=%llu total=%llums max=%llums",(unsigned long long)gTimeLibrary.count.load(),ms(gTimeLibrary.total.load()),ms(gTimeLibrary.slowest.load()));
 row("T function n=%llu total=%llums max=%llums",
  (unsigned long long)gTimeFunction.count.load(),ms(gTimeFunction.total.load()),ms(gTimeFunction.slowest.load()));
 row("G commit-to-complete n=%llu total=%llums max=%llums mean=%lluus",(unsigned long long)gTimeEncodeToCommit.count.load(),ms(gTimeEncodeToCommit.total.load()),
  ms(gTimeEncodeToCommit.slowest.load()),(unsigned long long)(gTimeEncodeToCommit.count.load()?gTimeEncodeToCommit.total.load()/gTimeEncodeToCommit.count.load():0));
 row("J scheduled wait n=%llu total=%llums max=%llums",(unsigned long long)gTimeWaitScheduled.count.load(),ms(gTimeWaitScheduled.total.load()),ms(gTimeWaitScheduled.slowest.load()));
 row("J completed wait n=%llu total=%llums max=%llums",(unsigned long long)gTimeWaitCompleted.count.load(),ms(gTimeWaitCompleted.total.load()),ms(gTimeWaitCompleted.slowest.load()));
 row("J resource wait n=%llu total=%llums max=%llums",(unsigned long long)gTimeResourceWait.count.load(),ms(gTimeResourceWait.total.load()),ms(gTimeResourceWait.slowest.load()));
 row("J resource checks=%llu skipped=%llu",(unsigned long long)gResourceChecks.load(),(unsigned long long)gResourceSkipped.load());
 row("J surface cache n=%llu bytes=%llu dup=%llu us=%llu max=%llu clamped=%llu",(unsigned long long)gTimeSurfaceFlush.count.load(),
  (unsigned long long)gSurfaceFlushBytes.load(),(unsigned long long)gSurfaceFlushDuplicates.load(),
  (unsigned long long)gTimeSurfaceFlush.total.load(),(unsigned long long)gTimeSurfaceFlush.slowest.load(),(unsigned long long)gFlushClamped.load());
 row("J surface cache shown-left n=%llu bytes=%llu",(unsigned long long)gSurfaceFlushSkipped.load(),(unsigned long long)gSurfaceFlushSkippedBytes.load());
 row("J surface cache seed-left n=%llu bytes=%llu (metal18)",(unsigned long long)gSeedSkipped.load(),(unsigned long long)gSeedSkippedBytes.load());
 row("J surface cache seed-unchanged n=%llu bytes=%llu seed-first n=%llu bytes=%llu seed-changed n=%llu bytes=%llu (metal19)",
     (unsigned long long)gSeedUnchanged.load(),(unsigned long long)gSeedUnchangedBytes.load(),(unsigned long long)gSeedFirst.load(),
     (unsigned long long)gSeedFirstBytes.load(),(unsigned long long)gSeedChanged.load(),(unsigned long long)gSeedChangedBytes.load());
 row("J surface cache commits n=%llu us=%llu max=%llu shared-among-cores=%llu (metal19: the committing thread's wait)",
     (unsigned long long)gTimeSurfaceFlushCommit.count.load(),(unsigned long long)gTimeSurfaceFlushCommit.total.load(),
     (unsigned long long)gTimeSurfaceFlushCommit.slowest.load(),(unsigned long long)gSurfaceFlushParallel.load());
 // The runtime's VkPipeline makings (the creation log, METAL2VULKAN_LOG_PIPELINES; they happen at draws, not at the state's creation) and
 // its shader cache: where the driver's compile time goes.
 if(gDevice) {
  // The runtime's work counts (shadows, kept backings, copies, merges...), nonzero ones: in their own file, too long for rows.
  static char counts[16384];
  nmb_device_work_counts(gDevice,counts,sizeof counts);
  char path[128];snprintf(path,sizeof path,"/var/tmp/sweetm2v-counts.%s.txt",getprogname());
  if(FILE *f=fopen(path,"w")){fputs(counts,f);fputc('\n',f);fclose(f);}
 }
 {
  // PanVK's batches by call site (sweet.drm.c sweet_drm_batch_sites): offsets in libvulkan_panfrost.dylib.
  static int (*sites)(unsigned long long *,int)=[]{
   void *image=dlopen("/usr/local/lib/libvulkan_panfrost.dylib",RTLD_NOLOAD|RTLD_LAZY);
   return (int (*)(unsigned long long *,int))(image?dlsym(image,"sweet_drm_batch_sites"):nullptr);
  }();
  unsigned long long y[7*12]={};const int n=sites?sites(y,12):0;
  for(int i=0;i<n;i++)row("Y%d %llx<%llx<%llx<%llx n%llu f%llu v%llu",i,y[7*i],y[7*i+1],y[7*i+2],y[7*i+3],y[7*i+4],y[7*i+5],y[7*i+6]);
 }
 {
  uint64_t z[11]={};nmb_split_reasons(z);
  row("Z split%llu img%llu sto%llu loc%llu ref%llu sh%llu st%llu vw%llu dsp%llu bar%llu ord%llu",
   (unsigned long long)z[0],(unsigned long long)z[1],(unsigned long long)z[2],(unsigned long long)z[3],(unsigned long long)z[4],
   (unsigned long long)z[5],(unsigned long long)z[6],(unsigned long long)z[7],(unsigned long long)z[8],(unsigned long long)z[9],
   (unsigned long long)z[10]);
 }
 if(gDevice && indexCalls().counts) {
  uint64_t k[4]={};indexCalls().counts(k);
  row("I indices: measured%llu remembered%llu by the GPU%llu | buffers written late%llu",(unsigned long long)k[0],(unsigned long long)k[1],
   (unsigned long long)k[2],(unsigned long long)k[3]);
 }
 uint64_t work[10]={};
 if(gDevice && nmb_device_work_stats(gDevice,work)) {
  row("V vkpipe n=%llu total=%llums max=%llums waited=%llums failed=%llu",
   (unsigned long long)work[0],ms(work[1]),ms(work[2]),ms(work[3]),(unsigned long long)work[4]);
  row("V cache hit%llu miss%llu wr%llu | msg i%llu w%llu",(unsigned long long)work[7],(unsigned long long)work[8],(unsigned long long)work[9],(unsigned long long)work[5],
   (unsigned long long)work[6]);
  char warning[200];size_t n=nmb_last_warning(warning,sizeof warning);
  if(n){row("W %.86s",warning);if(n>86)row("Wb %.86s",warning+86);}
 }
 {
  std::lock_guard<std::mutex> lock(gProblemLock);
  char formats[160];native_bridge_metal_formats_locked(formats,sizeof formats);row("F %.86s",formats);
  row("P0 %.86s",gLastProblems[0]);row("P0b %.86s",strlen(gLastProblems[0])>86?gLastProblems[0]+86:"");
  row("P1 %.86s",gLastProblems[1]);row("P1b %.86s",strlen(gLastProblems[1])>86?gLastProblems[1]+86:"");
 }
 {
  std::lock_guard<std::mutex> lock(gCommitLock);
  const uint32_t newest=(uint32_t)gCommits.load();
  row("%s","Q timing v2: per-buffer API counts; ctc=commit-to-callback; age includes caller idle");
  for(uint32_t k=0;k<20 && k<newest;k++) {
   const CommitRecord &r=gCommitRing[(newest-k)%32];
   if(r.index!=newest-k)continue;
   row("K%u t=%llu.%03llus rp%u dr%u kpx%llu cs%u bl%u ch%u ctc=%lluus",r.index,(unsigned long long)(r.committedUs/1000000),(unsigned long long)((r.committedUs/1000)%1000),
    r.work.passes,r.work.draws,(unsigned long long)(r.work.pixels>>10),r.work.dispatches,r.work.blits,r.chains,(unsigned long long)r.callbackUs);
   if(k<4)row("E%u age=%lluus scheduled=%lldus",r.index,(unsigned long long)r.ageUs,(long long)r.scheduledUs);
  }
 }
 return at;
}

extern "C" size_t native_bridge_metal_formats(char *out,size_t size) {
 std::lock_guard<std::mutex> lock(gProblemLock);
 return native_bridge_metal_formats_locked(out,size);
}
