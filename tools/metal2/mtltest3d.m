/*
 * mtltest3d: what a 3D program asks of Metal, through the apps' driver (metal2), without an app: this phone has no way to
 * install one yet. First small pictures with known results (depth, culling, vertex descriptors, mipmaps, cube, array and
 * volume textures, ASTC, shadow comparison, stencil, multisampling, instances and data that steps by them, compute into
 * vertices, blending, indirect draws, half floats, visibility counts, argument buffers, a pass encoded by two threads, a
 * view with its channels swapped, an app's screen), each compared pixel by pixel; then a scene at the size of the screen
 * for 240 frames: a shadow map, 600 crates with a draw call each, a ground of 32768 triangles, 2000 sparks. Last, each in a
 * process of its own because the driver asks Apple's compiler for them: a shader from its source, Core Image's filters, a
 * Core Image kernel from its source.
 *
 * Log: /var/tmp/sweetmtl3d.log and the kernel's log, one line a test, "ok" or "WRONG", and at the end "mtltest3d: RESULT ...".
 * The last frame, a quarter of its size, as a PPM in base64: /var/tmp/sweetmtl3d-picture.txt. Runs from root.cmd once for each
 * build of it, a minute after SpringBoard is there (/var/tmp/sweetmtl3d.done holds the build it was done for). (Round 90's waited
 * for sweetaccel-d, which this phone has not had since the kernel does its work: five minutes, and the boot was over before.)
 */
#import <Foundation/Foundation.h>
#import <IOSurface/IOSurfaceRef.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreImage/CoreImage.h>
#import <Metal/Metal.h>
#import <objc/runtime.h>
#include <dlfcn.h>
#include <execinfo.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <signal.h>
#include <simd/simd.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define LIB "/usr/local/share/sweet/mtltest3d.metallib"
#define DONE "/var/tmp/sweetmtl3d.done"
#define BUILD __DATE__ " " __TIME__
#define SIZE 64                                   /* the small pictures */

extern char **environ;
static FILE *out;
static const char *volatile g_step = "start";     /* what was being done, for the crash line */
static int g_ok, g_wrong;
static id<MTLDevice> dev;
static id<MTLCommandQueue> queue;
static id<MTLLibrary> lib;

/* into the file, and into the kernel's log: that takes a line written to /dev/null if it begins with "sweetexc: " (patch 0221) */
static void line_out(const char *text)
{
	char line[256];
	const int n = snprintf(line, sizeof(line), "sweetexc: mtltest3d: %s\n", text), fd = open("/dev/null", O_WRONLY);
	if (fd >= 0) {
		write(fd, line, n < (int)sizeof(line) ? n : sizeof(line) - 1);
		close(fd);
	}
	dprintf(fileno(out), "[%s %d] mtltest3d: %s\n", getprogname(), getpid(), text);
}

static void say(NSString *fmt, ...) NS_FORMAT_FUNCTION(1, 2);
static void say(NSString *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	NSString *s = [[NSString alloc] initWithFormat:fmt arguments:ap];
	va_end(ap);
	line_out(s.UTF8String);
}

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static void on_signal(int sig)
{
	char line[300];
	snprintf(line, sizeof(line), "RESULT %s (signal %d) during \"%s\"; before it %d ok, %d WRONG",
		 sig == SIGALRM ? "timeout" : "crashed", sig, g_step, g_ok, g_wrong);
	line_out(line);
	/* where, so that the next one is found without another round (round 95: Core Image's was looked for in Apple's code) */
	for (int i = 0; i < 6; i++)                 /* (a second crash, in here: the process ends as it would have) */
		signal((const int[]){ SIGALRM, SIGSEGV, SIGBUS, SIGILL, SIGABRT, SIGTRAP }[i], SIG_DFL);
	void *at[24];
	const int n = backtrace(at, 24);
	for (int i = 1; i < n; i++) {
		Dl_info info = { 0 };
		dladdr(at[i], &info);
		const char *image = info.dli_fname ? strrchr(info.dli_fname, '/') : NULL;
		snprintf(line, sizeof(line), "  %d %s+0x%lx %s+0x%lx", i, image ? image + 1 : "?", (long)at[i] - (long)info.dli_fbase,
			 info.dli_sname ? info.dli_sname : "?", info.dli_saddr ? (long)at[i] - (long)info.dli_saddr : 0);
		line_out(line);
	}
	_exit(3);
}

static void verdict(BOOL ok, NSString *what)
{
	ok ? g_ok++ : g_wrong++;
	say(@"%@ %s: %@", ok ? @"ok   " : @"WRONG", g_step, what);
}

/* ---- the small pictures ---- */

typedef struct {
	simd_float4 rect, color;
	float z, pad[3];
} Flat;

static id<MTLTexture> texture(MTLPixelFormat format, MTLTextureUsage usage, BOOL mips, int samples)
{
	MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:SIZE height:SIZE mipmapped:mips];
	d.usage = usage;
	d.storageMode = samples > 1 || format == MTLPixelFormatDepth32Float || format == MTLPixelFormatDepth32Float_Stencil8
		? MTLStorageModePrivate : MTLStorageModeShared;
	if (samples > 1) {
		d.textureType = MTLTextureType2DMultisample;
		d.sampleCount = samples;
	}
	return [dev newTextureWithDescriptor:d];
}

static id<MTLTexture> target(void)
{
	return texture(MTLPixelFormatBGRA8Unorm, MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead, NO, 1);
}

static MTLRenderPassDescriptor *pass_into(id<MTLTexture> color, id<MTLTexture> depth, double cleared_depth)
{
	MTLRenderPassDescriptor *p = [MTLRenderPassDescriptor renderPassDescriptor];
	if (color) {
		p.colorAttachments[0].texture = color;
		p.colorAttachments[0].loadAction = MTLLoadActionClear;
		p.colorAttachments[0].storeAction = MTLStoreActionStore;
		p.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 1);
	}
	if (depth) {
		p.depthAttachment.texture = depth;
		p.depthAttachment.loadAction = MTLLoadActionClear;
		p.depthAttachment.storeAction = MTLStoreActionStore;
		p.depthAttachment.clearDepth = cleared_depth;
	}
	return p;
}

static id<MTLRenderPipelineState> pipeline(NSString *vertex, NSString *fragment, MTLPixelFormat color, MTLPixelFormat depth, int samples,
					   BOOL added, MTLVertexDescriptor *vertices)
{
	NSError *err = nil;
	MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
	d.vertexFunction = [lib newFunctionWithName:vertex];
	d.fragmentFunction = fragment ? [lib newFunctionWithName:fragment] : nil;
	d.colorAttachments[0].pixelFormat = color;
	d.depthAttachmentPixelFormat = depth;
	if (depth == MTLPixelFormatDepth32Float_Stencil8)
		d.stencilAttachmentPixelFormat = depth;
	d.rasterSampleCount = samples;
	d.vertexDescriptor = vertices;
	if (added) {
		d.colorAttachments[0].blendingEnabled = YES;
		d.colorAttachments[0].sourceRGBBlendFactor = MTLBlendFactorOne;
		d.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOne;
		d.colorAttachments[0].sourceAlphaBlendFactor = MTLBlendFactorZero;
		d.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorOne;
	}
	id<MTLRenderPipelineState> ps = [dev newRenderPipelineStateWithDescriptor:d error:&err];
	if (!ps)
		say(@"no pipeline of %@ and %@: %@", vertex, fragment, err);
	return ps;
}

static id<MTLRenderPipelineState> flat(NSString *fragment)
{
	return pipeline(@"flat_vertex", fragment, MTLPixelFormatBGRA8Unorm, MTLPixelFormatInvalid, 1, NO, nil);
}

static id<MTLDepthStencilState> depth_state(MTLCompareFunction f, BOOL write)
{
	MTLDepthStencilDescriptor *d = [MTLDepthStencilDescriptor new];
	d.depthCompareFunction = f;
	d.depthWriteEnabled = write;
	return [dev newDepthStencilStateWithDescriptor:d];
}

static id<MTLSamplerState> sampler(MTLSamplerMinMagFilter filter, BOOL mips, BOOL compare, BOOL arguments)
{
	MTLSamplerDescriptor *d = [MTLSamplerDescriptor new];
	d.minFilter = d.magFilter = filter;
	d.mipFilter = mips ? MTLSamplerMipFilterLinear : MTLSamplerMipFilterNotMipmapped;
	d.sAddressMode = d.tAddressMode = compare ? MTLSamplerAddressModeClampToEdge : MTLSamplerAddressModeRepeat;
	if (compare)
		d.compareFunction = MTLCompareFunctionLess;
	if (mips)
		d.maxAnisotropy = 4;
	d.supportArgumentBuffers = arguments;
	return [dev newSamplerStateWithDescriptor:d];
}

static void quad(id<MTLRenderCommandEncoder> e, float x0, float y0, float x1, float y1, float z, simd_float4 color)
{
	Flat f = { { x0, y0, x1, y1 }, color, z, { 0 } };
	[e setVertexBytes:&f length:sizeof(f) atIndex:0];
	[e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6];
}

static BOOL done(id<MTLCommandBuffer> cb)
{
	[cb commit];
	[cb waitUntilCompleted];
	if (cb.status == MTLCommandBufferStatusCompleted)
		return YES;
	verdict(NO, [NSString stringWithFormat:@"the command buffer ended with status %ld, %@", (long)cb.status, cb.error]);
	return NO;
}

/* every pixel of `t` against want(x, y) (0xAARRGGBB), each channel at most `off` away */
static void compare(id<MTLTexture> t, int off, uint32_t (^want)(int x, int y))
{
	uint32_t *p = calloc(SIZE * SIZE, 4), got = 0, wanted = 0;
	int bad = 0, at = 0;
	[t getBytes:p bytesPerRow:SIZE * 4 fromRegion:MTLRegionMake2D(0, 0, SIZE, SIZE) mipmapLevel:0];
	for (int i = 0; i < SIZE * SIZE; i++) {
		const uint32_t w = want(i % SIZE, i / SIZE);
		BOOL differs = NO;
		for (int c = 0; c < 32; c += 8)
			differs |= abs((int)(p[i] >> c & 255) - (int)(w >> c & 255)) > off;
		if (differs && !bad++) {
			got = p[i];
			wanted = w;
			at = i;
		}
	}
	free(p);
	verdict(bad == 0, bad ? [NSString stringWithFormat:@"%d of %d pixels, the first at %d,%d: %08x, not %08x", bad, SIZE * SIZE, at % SIZE,
				 at / SIZE, got, wanted] : @"every pixel");
}

#define RED ((simd_float4){ 1, 0, 0, 1 })
#define GREEN ((simd_float4){ 0, 1, 0, 1 })
#define BLUE ((simd_float4){ 0, 0, 1, 1 })
#define WHITE ((simd_float4){ 1, 1, 1, 1 })
static const uint32_t FOUR[4] = { 0xffff0000, 0xff00ff00, 0xff0000ff, 0xffffff00 };

/* one draw of `ps` over all of a new target */
static id<MTLTexture> drawn(id<MTLRenderPipelineState> ps, void (^with)(id<MTLRenderCommandEncoder> e))
{
	if (!ps) {
		verdict(NO, @"no pipeline");
		return nil;
	}
	id<MTLTexture> t = target();
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass_into(t, nil, 0)];
	[e setRenderPipelineState:ps];
	with(e);
	quad(e, -1, -1, 1, 1, 0.5f, WHITE);
	[e endEncoding];
	return done(cb) ? t : nil;
}

static void test_depth(void)
{
	id<MTLRenderPipelineState> ps = pipeline(@"flat_vertex", @"flat_fragment", MTLPixelFormatBGRA8Unorm, MTLPixelFormatDepth32Float, 1, NO, nil);
	for (int greater = 0; greater < 2 && ps; greater++) {
		g_step = greater ? "depth, the farthest wins" : "depth, the nearest wins";
		id<MTLTexture> t = target(), z = texture(MTLPixelFormatDepth32Float, MTLTextureUsageRenderTarget, NO, 1);
		id<MTLCommandBuffer> cb = [queue commandBuffer];
		id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass_into(t, z, greater ? 0 : 1)];
		[e setRenderPipelineState:ps];
		[e setDepthStencilState:depth_state(greater ? MTLCompareFunctionGreater : MTLCompareFunctionLess, YES)];
		quad(e, -1, -1, 1, 1, 0.8f, RED);
		quad(e, -1, -1, 0, 1, 0.2f, GREEN);          /* the left half */
		quad(e, -1, -1, 1, 1, 0.5f, BLUE);
		[e endEncoding];
		if (done(cb))
			compare(t, 0, ^uint32_t(int x, int y) { return greater ? 0xffff0000 : x < 32 ? 0xff00ff00 : 0xff0000ff; });
	}
}

static void test_culling(void)
{
	g_step = "culling";
	id<MTLTexture> t = drawn(flat(@"flat_fragment"), ^(id<MTLRenderCommandEncoder> e) {
		[e setCullMode:MTLCullModeBack];
		[e setFrontFacingWinding:MTLWindingCounterClockwise];
		quad(e, -1, -1, 0, 1, 0.5f, GREEN);          /* as it is: corner 0, 1, 2 go round against the clock */
		quad(e, 1, -1, 0, 1, 0.5f, RED);             /* turned over */
		[e setFrontFacingWinding:MTLWindingClockwise];
	});
	if (t)
		compare(t, 0, ^uint32_t(int x, int y) { return x < 32 ? 0xff00ff00 : 0xff000000; });
}

static void test_fetch(void)
{
	g_step = "vertex descriptor, 32-bit indices, base vertex";
	MTLVertexDescriptor *vd = [MTLVertexDescriptor vertexDescriptor];
	vd.attributes[0].format = MTLVertexFormatFloat3;
	vd.attributes[1].format = MTLVertexFormatHalf2;
	vd.attributes[1].offset = 12;
	vd.attributes[2].format = MTLVertexFormatUChar4Normalized;
	vd.attributes[2].offset = 16;
	for (int i = 0; i < 3; i++)
		vd.attributes[i].bufferIndex = 3;
	vd.layouts[3].stride = 20;
	id<MTLRenderPipelineState> ps = pipeline(@"fetch_vertex", @"fetched_fragment", MTLPixelFormatBGRA8Unorm, MTLPixelFormatInvalid, 1, NO, vd);
	struct __attribute__((packed)) { float p[3]; uint16_t uv[2]; uint8_t c[4]; } v[4];
	id<MTLBuffer> vb = [dev newBufferWithLength:sizeof(v) + 100 * sizeof(v[0]) options:MTLResourceStorageModeShared];
	id<MTLBuffer> ib = [dev newBufferWithLength:6 * 4 + 256 options:MTLResourceStorageModeShared];
	const uint32_t index[6] = { 70000, 70001, 70002, 70001, 70003, 70002 };
	for (int i = 0; i < 4; i++) {
		v[i].p[0] = i & 1 ? 1 : -1;
		v[i].p[1] = i & 2 ? -1 : 1;
		v[i].p[2] = 0.5f;
		v[i].uv[0] = v[i].uv[1] = 0x3800;            /* 0.5 */
		memcpy(v[i].c, (uint8_t[4]){ 255, 128, 64, 255 }, 4);
	}
	memcpy((char *)vb.contents + 100 * sizeof(v[0]), v, sizeof(v));
	memcpy((char *)ib.contents + 256, index, sizeof(index));
	if (!ps)
		return verdict(NO, @"no pipeline");
	id<MTLTexture> t = target();
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass_into(t, nil, 0)];
	[e setRenderPipelineState:ps];
	[e setVertexBuffer:vb offset:0 atIndex:3];
	[e drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:6 indexType:MTLIndexTypeUInt32 indexBuffer:ib indexBufferOffset:256
		   instanceCount:1 baseVertex:100 - 70000 baseInstance:0];
	[e endEncoding];
	if (done(cb))
		compare(t, 1, ^uint32_t(int x, int y) { return 0xffff8040; });
}

static void test_mipmaps(void)
{
	id<MTLSamplerState> s = sampler(MTLSamplerMinMagFilterLinear, YES, NO, NO);
	id<MTLTexture> pic = texture(MTLPixelFormatBGRA8Unorm, MTLTextureUsageShaderRead, YES, 1);
	uint32_t *p = malloc(SIZE * SIZE * 4);
	g_step = "levels of a texture";
	for (int l = 0; l < 4; l++) {
		for (int i = 0; i < SIZE * SIZE; i++)
			p[i] = FOUR[l];
		[pic replaceRegion:MTLRegionMake2D(0, 0, SIZE >> l, SIZE >> l) mipmapLevel:l withBytes:p bytesPerRow:(SIZE >> l) * 4];
	}
	id<MTLTexture> t = drawn(flat(@"level_fragment"), ^(id<MTLRenderCommandEncoder> e) {
		[e setFragmentTexture:pic atIndex:0];
		[e setFragmentSamplerState:s atIndex:0];
	});
	if (t)
		compare(t, 1, ^uint32_t(int x, int y) { return FOUR[(x < 32 ? 0 : 1) + (y < 32 ? 0 : 2)]; });

	g_step = "generateMipmaps";
	for (int i = 0; i < SIZE * SIZE; i++)
		p[i] = (i % SIZE + i / SIZE) & 1 ? 0xffffffff : 0xff000000;
	id<MTLTexture> board = texture(MTLPixelFormatBGRA8Unorm, MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget, YES, 1);
	[board replaceRegion:MTLRegionMake2D(0, 0, SIZE, SIZE) mipmapLevel:0 withBytes:p bytesPerRow:SIZE * 4];
	free(p);
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	id<MTLBlitCommandEncoder> b = [cb blitCommandEncoder];
	[b generateMipmapsForTexture:board];
	[b endEncoding];
	if (!done(cb))
		return;
	t = drawn(flat(@"last_level_fragment"), ^(id<MTLRenderCommandEncoder> e) {
		[e setFragmentTexture:board atIndex:0];
		[e setFragmentSamplerState:s atIndex:0];
	});
	if (t)
		compare(t, 2, ^uint32_t(int x, int y) { return 0xff808080; });
}

static void test_shapes(void)
{
	static const uint32_t six[6] = { 0xffff0000, 0xff00ff00, 0xff0000ff, 0xffffff00, 0xffff00ff, 0xff00ffff };
	id<MTLSamplerState> s = sampler(MTLSamplerMinMagFilterNearest, NO, NO, NO);
	uint32_t p[16 * 16];

	g_step = "a cube of textures";
	MTLTextureDescriptor *d = [MTLTextureDescriptor textureCubeDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm size:16 mipmapped:NO];
	id<MTLTexture> cube = [dev newTextureWithDescriptor:d];
	for (int f = 0; f < 6; f++) {
		for (int i = 0; i < 256; i++)
			p[i] = six[f];
		[cube replaceRegion:MTLRegionMake2D(0, 0, 16, 16) mipmapLevel:0 slice:f withBytes:p bytesPerRow:64 bytesPerImage:1024];
	}
	id<MTLTexture> t = drawn(flat(@"cube_fragment"), ^(id<MTLRenderCommandEncoder> e) {
		[e setFragmentTexture:cube atIndex:0];
		[e setFragmentSamplerState:s atIndex:0];
	});
	if (t)
		compare(t, 0, ^uint32_t(int x, int y) { return six[(int)((x + 0.5) / 64 * 6)]; });

	g_step = "array and volume textures";
	d = [MTLTextureDescriptor new];
	d.pixelFormat = MTLPixelFormatBGRA8Unorm;
	d.width = d.height = 16;
	d.textureType = MTLTextureType2DArray;
	d.arrayLength = 4;
	id<MTLTexture> array = [dev newTextureWithDescriptor:d];
	d.textureType = MTLTextureType3D;
	d.arrayLength = 1;
	d.depth = 4;
	id<MTLTexture> volume = [dev newTextureWithDescriptor:d];
	for (int f = 0; f < 4; f++) {
		for (int i = 0; i < 256; i++)
			p[i] = FOUR[f];
		[array replaceRegion:MTLRegionMake2D(0, 0, 16, 16) mipmapLevel:0 slice:f withBytes:p bytesPerRow:64 bytesPerImage:1024];
		for (int i = 0; i < 256; i++)
			p[i] = FOUR[3 - f];
		[volume replaceRegion:MTLRegionMake3D(0, 0, f, 16, 16, 1) mipmapLevel:0 slice:0 withBytes:p bytesPerRow:64 bytesPerImage:1024];
	}
	t = drawn(flat(@"layers_fragment"), ^(id<MTLRenderCommandEncoder> e) {
		[e setFragmentTexture:array atIndex:0];
		[e setFragmentTexture:volume atIndex:1];
		[e setFragmentSamplerState:s atIndex:0];
	});
	if (t)
		compare(t, 0, ^uint32_t(int x, int y) { return FOUR[y < 32 ? x / 16 : 3 - x / 16]; });

	/* one block of 4 x 4 pixels, all of one colour ("void extent"): 0xff80 40 as 16-bit numbers */
	g_step = "ASTC, the format of games for this system";
	static const uint8_t block[16] = { 0xfc, 0xfd, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x80, 0x80, 0x40, 0x40, 0xff, 0xff };
	d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatASTC_4x4_LDR width:4 height:4 mipmapped:NO];
	id<MTLTexture> astc = [dev newTextureWithDescriptor:d];
	if (!astc)
		return verdict(NO, @"no such texture");
	[astc replaceRegion:MTLRegionMake2D(0, 0, 4, 4) mipmapLevel:0 withBytes:block bytesPerRow:16];
	t = drawn(flat(@"texture_fragment"), ^(id<MTLRenderCommandEncoder> e) {
		[e setFragmentTexture:astc atIndex:0];
		[e setFragmentSamplerState:s atIndex:0];
	});
	if (t)
		compare(t, 1, ^uint32_t(int x, int y) { return 0xffff8040; });
}

static void test_shadow_and_stencil(void)
{
	g_step = "depth compared in a shader (shadows)";
	id<MTLTexture> z = texture(MTLPixelFormatDepth32Float, MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead, NO, 1), t = target();
	id<MTLRenderPipelineState> only = pipeline(@"flat_vertex", nil, MTLPixelFormatInvalid, MTLPixelFormatDepth32Float, 1, NO, nil);
	id<MTLRenderPipelineState> look = flat(@"compare_fragment");
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	if (only && look) {
		id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass_into(nil, z, 1)];
		[e setRenderPipelineState:only];
		[e setDepthStencilState:depth_state(MTLCompareFunctionLess, YES)];
		quad(e, 0, -1, 1, 1, 0.25f, WHITE);          /* the right half is nearer than what asks */
		[e endEncoding];
		e = [cb renderCommandEncoderWithDescriptor:pass_into(t, nil, 0)];
		[e setRenderPipelineState:look];
		[e setFragmentTexture:z atIndex:0];
		[e setFragmentSamplerState:sampler(MTLSamplerMinMagFilterNearest, NO, YES, NO) atIndex:0];
		quad(e, -1, -1, 1, 1, 0.5f, WHITE);
		[e endEncoding];
		if (done(cb))
			compare(t, 0, ^uint32_t(int x, int y) { return x < 32 ? 0xffffffff : 0xff000000; });
	} else {
		verdict(NO, @"no pipeline");
	}

	g_step = "stencil";
	z = texture(MTLPixelFormatDepth32Float_Stencil8, MTLTextureUsageRenderTarget, NO, 1);
	t = target();
	id<MTLRenderPipelineState> ps = pipeline(@"flat_vertex", @"flat_fragment", MTLPixelFormatBGRA8Unorm, MTLPixelFormatDepth32Float_Stencil8, 1,
						 NO, nil);
	if (!ps)
		return verdict(NO, @"no pipeline");
	MTLDepthStencilDescriptor *mark = [MTLDepthStencilDescriptor new], *where = [MTLDepthStencilDescriptor new];
	mark.frontFaceStencil.depthStencilPassOperation = mark.backFaceStencil.depthStencilPassOperation = MTLStencilOperationReplace;
	where.frontFaceStencil.stencilCompareFunction = where.backFaceStencil.stencilCompareFunction = MTLCompareFunctionEqual;
	cb = [queue commandBuffer];
	MTLRenderPassDescriptor *p = pass_into(t, z, 1);
	p.stencilAttachment.texture = z;
	p.stencilAttachment.loadAction = MTLLoadActionClear;
	id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:p];
	[e setRenderPipelineState:ps];
	[e setStencilReferenceValue:7];
	[e setDepthStencilState:[dev newDepthStencilStateWithDescriptor:mark]];
	quad(e, -1, 0, 1, 1, 0.5f, BLUE);                    /* the upper half */
	[e setDepthStencilState:[dev newDepthStencilStateWithDescriptor:where]];
	quad(e, -1, -1, 0, 1, 0.5f, GREEN);                  /* the left half, where marked */
	[e endEncoding];
	if (done(cb))
		compare(t, 0, ^uint32_t(int x, int y) { return y >= 32 ? 0xff000000 : x < 32 ? 0xff00ff00 : 0xff0000ff; });
}

static void test_multisampling(void)
{
	g_step = "four samples a pixel";
	if (![dev supportsTextureSampleCount:4])
		return verdict(NO, @"not supported");
	id<MTLTexture> many = texture(MTLPixelFormatBGRA8Unorm, MTLTextureUsageRenderTarget, NO, 4), t = target();
	id<MTLRenderPipelineState> ps = pipeline(@"flat_vertex", @"flat_fragment", MTLPixelFormatBGRA8Unorm, MTLPixelFormatInvalid, 4, NO, nil);
	if (!many || !ps)
		return verdict(NO, @"no texture or no pipeline");
	MTLRenderPassDescriptor *p = pass_into(many, nil, 0);
	p.colorAttachments[0].resolveTexture = t;
	p.colorAttachments[0].storeAction = MTLStoreActionMultisampleResolve;
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:p];
	[e setRenderPipelineState:ps];
	quad(e, -1, -1, 1.0f / 64, 1, 0.5f, WHITE);          /* to the middle of column 32 */
	[e endEncoding];
	if (!done(cb))
		return;
	uint32_t row[SIZE];
	[t getBytes:row bytesPerRow:SIZE * 4 fromRegion:MTLRegionMake2D(0, 20, SIZE, 1) mipmapLevel:0];
	const int edge = row[32] & 255;
	verdict((row[31] & 255) == 255 && (row[33] & 255) == 0 && edge > 60 && edge < 195,
		[NSString stringWithFormat:@"across the edge %u, %d, %u", row[31] & 255, edge, row[33] & 255]);
}

/* data that steps by instances, in draws whose first vertex and first instance are not 0 (PanVK 3s): eight columns, a draw
 * each, every instance over all of its column, so the last one's colour stays */
static void test_steps(void)
{
	enum { COLUMNS = 8, COLORS = 64 };
	static const struct { uint16_t first, instances, base; BOOL indexed; } how[COLUMNS] = {
		{ 0, 1, 9, NO }, { 0, 5, 0, NO }, { 0, 7, 3, NO }, { 6, 5, 0, NO }, { 100, 12, 2, NO }, { 6, 9, 0, YES }, { 100, 10, 5, YES }, { 100, 1, 4, YES },
	};
	static const float corners[6][2] = { { -1, -1 }, { 1, -1 }, { -1, 1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
	static const uint16_t index[6] = { 40, 41, 42, 43, 44, 45 };
	const float half[2] = { 0.5f, 0.5f };
	float (*at)[3] = calloc(106, sizeof(*at));
	uint8_t (*colors)[4] = calloc(COLORS, sizeof(*colors));
	for (int i = 0; i < 106; i++) {
		const int c = i < 12 ? i % 6 : i - 100;              /* vertices 0 to 11 and 100 to 105 are corners, the others lie outside */
		at[i][0] = c < 0 ? 5 : corners[c][0];
		at[i][1] = c < 0 ? 5 : corners[c][1];
		at[i][2] = 0.5f;
	}
	for (int i = 0; i < COLORS; i++)
		memcpy(colors[i], (uint8_t[4]){ i * 4, 255 - i * 4, 64, 255 }, 4);
	id<MTLBuffer> positions = [dev newBufferWithBytes:at length:106 * sizeof(*at) options:MTLResourceStorageModeShared];
	id<MTLBuffer> by_instance = [dev newBufferWithBytes:colors length:COLORS * sizeof(*colors) options:MTLResourceStorageModeShared];
	id<MTLBuffer> ib = [dev newBufferWithBytes:index length:sizeof(index) options:MTLResourceStorageModeShared];
	free(at);
	free(colors);
	for (int rate = 1; rate <= 3; rate += 2) {
		g_step = rate == 1 ? "data by instance, a later first vertex" : "data by three instances, a later first vertex";
		MTLVertexDescriptor *vd = [MTLVertexDescriptor vertexDescriptor];
		vd.attributes[0].format = MTLVertexFormatFloat3;
		vd.attributes[0].bufferIndex = 3;
		vd.layouts[3].stride = 12;
		vd.attributes[1].format = MTLVertexFormatFloat2;
		vd.attributes[1].bufferIndex = 4;
		vd.layouts[4].stride = 8;
		vd.layouts[4].stepFunction = MTLVertexStepFunctionConstant;
		vd.layouts[4].stepRate = 0;
		vd.attributes[2].format = MTLVertexFormatUChar4Normalized;
		vd.attributes[2].bufferIndex = 5;
		vd.layouts[5].stride = 4;
		vd.layouts[5].stepFunction = MTLVertexStepFunctionPerInstance;
		vd.layouts[5].stepRate = rate;
		id<MTLRenderPipelineState> ps = pipeline(@"fetch_vertex", @"fetched_fragment", MTLPixelFormatBGRA8Unorm, MTLPixelFormatInvalid, 1, NO, vd);
		if (!ps) {
			verdict(NO, @"no pipeline");
			continue;
		}
		id<MTLTexture> t = target();
		id<MTLCommandBuffer> cb = [queue commandBuffer];
		id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass_into(t, nil, 0)];
		[e setRenderPipelineState:ps];
		[e setVertexBuffer:positions offset:0 atIndex:3];
		[e setVertexBytes:half length:sizeof(half) atIndex:4];
		[e setVertexBuffer:by_instance offset:0 atIndex:5];
		for (int c = 0; c < COLUMNS; c++) {
			[e setViewport:(MTLViewport){ c * SIZE / COLUMNS, 0, SIZE / COLUMNS, SIZE, 0, 1 }];
			if (how[c].indexed)
				[e drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:6 indexType:MTLIndexTypeUInt16 indexBuffer:ib indexBufferOffset:0
					   instanceCount:how[c].instances baseVertex:how[c].first - 40 baseInstance:how[c].base];
			else
				[e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:how[c].first vertexCount:6 instanceCount:how[c].instances
					 baseInstance:how[c].base];
		}
		[e endEncoding];
		if (done(cb))
			compare(t, 0, ^uint32_t(int x, int y) {
				const int c = x * COLUMNS / SIZE, n = how[c].base + (how[c].instances - 1) / rate;
				return 0xff000040 | (uint32_t)(n * 4) << 16 | (uint32_t)(255 - n * 4) << 8;
			});
	}
}

static void test_many(void)
{
	g_step = "4096 instances";
	id<MTLRenderPipelineState> ps = pipeline(@"instance_vertex", @"flat_fragment", MTLPixelFormatBGRA8Unorm, MTLPixelFormatInvalid, 1, NO, nil);
	id<MTLTexture> t = target();
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass_into(t, nil, 0)];
	if (ps) {
		[e setRenderPipelineState:ps];
		[e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6 instanceCount:4096];
	}
	[e endEncoding];
	if (done(cb))
		compare(t, 1, ^uint32_t(int x, int y) { return 0xff0000ff | (uint32_t)x << 16 | (uint32_t)y << 8; });

	g_step = "vertices made by a compute shader, drawn indirectly";
	NSError *err = nil;
	id<MTLComputePipelineState> make = [dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"make_vertices"] error:&err];
	ps = pipeline(@"made_vertex", @"flat_fragment", MTLPixelFormatBGRA8Unorm, MTLPixelFormatInvalid, 1, NO, nil);
	if (!make || !ps)
		return verdict(NO, [NSString stringWithFormat:@"no pipeline: %@", err]);
	id<MTLBuffer> made = [dev newBufferWithLength:384 * 32 options:MTLResourceStorageModePrivate];
	const uint32_t how[4] = { 384, 1, 0, 0 };
	id<MTLBuffer> indirect = [dev newBufferWithBytes:how length:sizeof(how) options:MTLResourceStorageModeShared];
	t = target();
	cb = [queue commandBuffer];
	id<MTLComputeCommandEncoder> c = [cb computeCommandEncoder];
	[c setComputePipelineState:make];
	[c setBuffer:made offset:0 atIndex:0];
	[c dispatchThreadgroups:MTLSizeMake(384 / 32, 1, 1) threadsPerThreadgroup:MTLSizeMake(32, 1, 1)];
	[c endEncoding];
	e = [cb renderCommandEncoderWithDescriptor:pass_into(t, nil, 0)];
	[e setRenderPipelineState:ps];
	[e setVertexBuffer:made offset:0 atIndex:0];
	[e drawPrimitives:MTLPrimitiveTypeTriangle indirectBuffer:indirect indirectBufferOffset:0];
	[e endEncoding];
	if (done(cb))
		compare(t, 1, ^uint32_t(int x, int y) {
			return 0xff000000 | (uint32_t)lrint(x / 8 * 255 / 7.0) << 16 | (uint32_t)lrint((7 - y / 8) * 255 / 7.0) << 8;
		});
}

static void test_blending(void)
{
	g_step = "four draws added";
	id<MTLRenderPipelineState> add = pipeline(@"flat_vertex", @"flat_fragment", MTLPixelFormatBGRA8Unorm, MTLPixelFormatInvalid, 1, YES, nil);
	id<MTLTexture> t = drawn(add, ^(id<MTLRenderCommandEncoder> e) {
		for (int i = 0; i < 3; i++)
			quad(e, -1, -1, 0, 1, 0.5f, (simd_float4){ 0.2f, 0, 0, 1 });
		[e setScissorRect:(MTLScissorRect){ 0, 0, 32, 32 }];   /* (then all of it in white: clipped to a quarter) */
	});
	if (t)
		compare(t, 1, ^uint32_t(int x, int y) { return x >= 32 ? 0xff000000 : y < 32 ? 0xffffffff : 0xff990000; });

	g_step = "half floats, brighter than white";
	id<MTLTexture> bright = texture(MTLPixelFormatRGBA16Float, MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead, NO, 1);
	add = pipeline(@"flat_vertex", @"flat_fragment", MTLPixelFormatRGBA16Float, MTLPixelFormatInvalid, 1, YES, nil);
	id<MTLRenderPipelineState> dark = flat(@"half_fragment");
	if (!bright || !add || !dark)
		return verdict(NO, @"no texture or no pipeline");
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass_into(bright, nil, 0)];
	[e setRenderPipelineState:add];
	quad(e, -1, -1, 1, 1, 0.5f, (simd_float4){ 1.5f, 0.5f, 0, 1 });
	quad(e, -1, -1, 1, 1, 0.5f, (simd_float4){ 1.5f, 0.5f, 0, 1 });
	[e endEncoding];
	t = target();
	e = [cb renderCommandEncoderWithDescriptor:pass_into(t, nil, 0)];
	[e setRenderPipelineState:dark];
	[e setFragmentTexture:bright atIndex:0];
	quad(e, -1, -1, 1, 1, 0.5f, WHITE);
	[e endEncoding];
	if (done(cb))
		compare(t, 1, ^uint32_t(int x, int y) { return 0xffbf4000; });
}

static void test_counting(void)
{
	g_step = "pixels counted as they are drawn (visibility)";
	id<MTLBuffer> counts = [dev newBufferWithLength:64 options:MTLResourceStorageModeShared];
	id<MTLRenderPipelineState> ps = flat(@"flat_fragment");
	MTLRenderPassDescriptor *p = pass_into(target(), nil, 0);
	p.visibilityResultBuffer = counts;
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:p];
	[e setRenderPipelineState:ps];
	[e setVisibilityResultMode:MTLVisibilityResultModeCounting offset:8];
	quad(e, -1, -1, 0, 1, 0.5f, WHITE);
	[e setVisibilityResultMode:MTLVisibilityResultModeDisabled offset:0];
	quad(e, -1, -1, 1, 1, 0.5f, WHITE);
	[e endEncoding];
	if (done(cb))
		verdict(((uint64_t *)counts.contents)[1] == 2048, [NSString stringWithFormat:@"%llu of 2048", ((uint64_t *)counts.contents)[1]]);
}

static void test_arguments(void)
{
	g_step = "an argument buffer";
	id<MTLFunction> f = [lib newFunctionWithName:@"argument_fragment"];
	id<MTLArgumentEncoder> a = [f newArgumentEncoderWithBufferIndex:0];
	if (!a)
		return verdict(NO, @"no encoder for it");
	id<MTLTexture> pic = texture(MTLPixelFormatBGRA8Unorm, MTLTextureUsageShaderRead, NO, 1);
	uint32_t *p = malloc(SIZE * SIZE * 4);
	for (int i = 0; i < SIZE * SIZE; i++)
		p[i] = i % SIZE < 32 ? 0xffffffff : 0xff808080;
	[pic replaceRegion:MTLRegionMake2D(0, 0, SIZE, SIZE) mipmapLevel:0 withBytes:p bytesPerRow:SIZE * 4];
	free(p);
	const simd_float4 tint = { 1, 0.5f, 0, 1 };
	id<MTLBuffer> tints = [dev newBufferWithBytes:&tint length:sizeof(tint) options:MTLResourceStorageModeShared];
	id<MTLBuffer> table = [dev newBufferWithLength:MAX(a.encodedLength, 16) options:MTLResourceStorageModeShared];
	[a setArgumentBuffer:table offset:0];
	[a setTexture:pic atIndex:0];
	[a setSamplerState:sampler(MTLSamplerMinMagFilterNearest, NO, NO, YES) atIndex:1];
	[a setBuffer:tints offset:0 atIndex:2];
	id<MTLTexture> t = drawn(flat(@"argument_fragment"), ^(id<MTLRenderCommandEncoder> e) {
		[e setFragmentBuffer:table offset:0 atIndex:0];
		[e useResource:pic usage:MTLResourceUsageRead | MTLResourceUsageSample];
		[e useResource:tints usage:MTLResourceUsageRead];
	});
	if (t)
		compare(t, 1, ^uint32_t(int x, int y) { return x < 32 ? 0xffff8000 : 0xff804000; });
}

static void test_indexed_indirect(void)
{
	g_step = "indexed triangles, their count in a buffer";
	id<MTLRenderPipelineState> ps = pipeline(@"made_vertex", @"flat_fragment", MTLPixelFormatBGRA8Unorm, MTLPixelFormatInvalid, 1, NO, nil);
	if (!ps)
		return verdict(NO, @"no pipeline");
	/* two halves of the target; the draw's first index and base vertex choose the right one, in green */
	float v[12][8];
	const float x[6] = { 0, 1, 0, 1, 1, 0 }, y[6] = { 0, 0, 1, 0, 1, 1 };
	for (int i = 0; i < 12; i++) {
		const float all[8] = { x[i % 6] - (i < 6), y[i % 6] * 2 - 1, 0.5f, 1, i < 6, i >= 6, 0, 1 };
		memcpy(v[i], all, sizeof(all));
	}
	const uint16_t index[9] = { 9, 9, 9, 0, 1, 2, 3, 4, 5 };
	/* from word 3 on: indices, instances, the first index, what is added to each, the first instance */
	const uint32_t draw[8] = { 0, 0, 0, 6, 1, 3, 6, 0 };
	id<MTLBuffer> vb = [dev newBufferWithBytes:v length:sizeof(v) options:MTLResourceStorageModeShared];
	id<MTLBuffer> ib = [dev newBufferWithBytes:index length:sizeof(index) options:MTLResourceStorageModeShared];
	id<MTLBuffer> db = [dev newBufferWithBytes:draw length:sizeof(draw) options:MTLResourceStorageModeShared];
	id<MTLTexture> t = target();
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass_into(t, nil, 0)];
	[e setRenderPipelineState:ps];
	[e setVertexBuffer:vb offset:0 atIndex:0];
	[e drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexType:MTLIndexTypeUInt16 indexBuffer:ib indexBufferOffset:0
		  indirectBuffer:db indirectBufferOffset:12];
	[e endEncoding];
	if (done(cb))
		compare(t, 0, ^uint32_t(int x, int y) { return x >= 32 ? 0xff00ff00 : 0xff000000; });
}

/*
 * metal52: a draw whose indices are not there yet as it is encoded. Half of them the program writes between the encoding and the commit
 * (Metal lets it), half a blit of the same command buffer writes into a Private buffer. Six frames each, the other half of the target
 * every time: the driver measures indices ahead (tools/panvk-ios/patch-panvk.py, 3p), and must see that these change.
 */
static void test_moving_indices(void)
{
	id<MTLRenderPipelineState> ps = pipeline(@"made_vertex", @"flat_fragment", MTLPixelFormatBGRA8Unorm, MTLPixelFormatInvalid, 1, NO, nil);
	float v[12][8];
	const float x[6] = { 0, 1, 0, 1, 1, 0 }, y[6] = { 0, 0, 1, 0, 1, 1 };
	for (int i = 0; i < 12; i++) {
		const float all[8] = { x[i % 6] - (i < 6), y[i % 6] * 2 - 1, 0.5f, 1, 0, 1, 0, 1 };
		memcpy(v[i], all, sizeof(all));
	}
	const uint16_t none[6] = { 0 }, half[2][6] = { { 0, 1, 2, 3, 4, 5 }, { 6, 7, 8, 9, 10, 11 } };
	id<MTLBuffer> vb = [dev newBufferWithBytes:v length:sizeof(v) options:MTLResourceStorageModeShared];
	for (int gpu = 0; gpu < 2; gpu++) {
		id<MTLBuffer> ib = [dev newBufferWithLength:sizeof(none) options:gpu ? MTLResourceStorageModePrivate : MTLResourceStorageModeShared];
		int wrong = 0;
		uint32_t seen = 0;
		g_step = gpu ? "indices a blit writes, six frames" : "indices written after the draw is encoded, six frames";
		if (!ps || !ib) {
			verdict(NO, @"no pipeline");
			continue;
		}
		for (int n = 0; n < 6; n++) {
			id<MTLTexture> t = target();
			id<MTLCommandBuffer> cb = [queue commandBuffer];
			if (gpu) {
				id<MTLBuffer> from = [dev newBufferWithBytes:half[n & 1] length:sizeof(none) options:MTLResourceStorageModeShared];
				id<MTLBlitCommandEncoder> b = [cb blitCommandEncoder];
				[b copyFromBuffer:from sourceOffset:0 toBuffer:ib destinationOffset:0 size:sizeof(none)];
				[b endEncoding];
			} else {
				memcpy(ib.contents, none, sizeof(none));
			}
			id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass_into(t, nil, 0)];
			[e setRenderPipelineState:ps];
			[e setVertexBuffer:vb offset:0 atIndex:0];
			[e drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:6 indexType:MTLIndexTypeUInt16 indexBuffer:ib indexBufferOffset:0];
			[e endEncoding];
			if (!gpu)
				memcpy(ib.contents, half[n & 1], sizeof(none));
			if (!done(cb)) {
				wrong = -1;
				break;
			}
			uint32_t p[2];
			[t getBytes:&p[0] bytesPerRow:4 fromRegion:MTLRegionMake2D(16, 32, 1, 1) mipmapLevel:0];
			[t getBytes:&p[1] bytesPerRow:4 fromRegion:MTLRegionMake2D(48, 32, 1, 1) mipmapLevel:0];
			if (p[n & 1] != 0xff00ff00 || p[!(n & 1)] != 0xff000000) {
				wrong++;
				seen = p[n & 1];
			}
		}
		if (wrong >= 0)
			verdict(wrong == 0, wrong ? [NSString stringWithFormat:@"%d of 6 frames drawn with other indices (last %08x)", wrong, seen] : @"");
	}
}

static void test_parts(void)
{
	g_step = "a pass encoded by two threads";
	id<MTLRenderPipelineState> ps = flat(@"flat_fragment");
	if (!ps)
		return verdict(NO, @"no pipeline");
	id<MTLTexture> t = target();
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	id<MTLParallelRenderCommandEncoder> all = [cb parallelRenderCommandEncoderWithDescriptor:pass_into(t, nil, 0)];
	if (!all)
		return verdict(NO, @"no encoder for it");
	id<MTLRenderCommandEncoder> one = [all renderCommandEncoder], two = [all renderCommandEncoder];
	/* the first one's scissors are not the second one's; the second one's draw goes over the first one's, whichever is encoded first */
	dispatch_apply(2, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^(size_t n) {
		id<MTLRenderCommandEncoder> e = n ? one : two;
		if (n)
			usleep(20000);
		[e setRenderPipelineState:ps];
		if (n)
			[e setScissorRect:(MTLScissorRect){ 0, 0, 32, 64 }];
		if (n)
			quad(e, -1, -1, 1, 1, 0.5f, RED);
		else
			quad(e, -1, -1, 1, 0, 0.5f, GREEN);
		[e endEncoding];
	});
	[all endEncoding];
	if (done(cb))
		compare(t, 0, ^uint32_t(int x, int y) { return y >= 32 ? 0xff00ff00 : x < 32 ? 0xffff0000 : 0xff000000; });
}

static void test_swapped(void)
{
	g_step = "a view of a texture with its channels swapped";
	id<MTLTexture> pic = texture(MTLPixelFormatBGRA8Unorm, MTLTextureUsageShaderRead | MTLTextureUsagePixelFormatView, NO, 1);
	uint32_t *p = malloc(SIZE * SIZE * 4);
	for (int i = 0; i < SIZE * SIZE; i++)
		p[i] = 0xff204080;
	[pic replaceRegion:MTLRegionMake2D(0, 0, SIZE, SIZE) mipmapLevel:0 withBytes:p bytesPerRow:SIZE * 4];
	free(p);
	const MTLTextureSwizzleChannels how = MTLTextureSwizzleChannelsMake(MTLTextureSwizzleBlue, MTLTextureSwizzleRed, MTLTextureSwizzleGreen,
									    MTLTextureSwizzleOne);
	id<MTLTexture> view = [pic newTextureViewWithPixelFormat:MTLPixelFormatBGRA8Unorm textureType:MTLTextureType2D levels:NSMakeRange(0, 1)
							  slices:NSMakeRange(0, 1) swizzle:how];
	if (!view)
		return verdict(NO, @"no view");
	id<MTLSamplerState> plain = sampler(MTLSamplerMinMagFilterNearest, NO, NO, NO);
	id<MTLTexture> t = drawn(flat(@"texture_fragment"), ^(id<MTLRenderCommandEncoder> e) {
		[e setFragmentTexture:view atIndex:0];
		[e setFragmentSamplerState:plain atIndex:0];
	});
	if (t)
		compare(t, 1, ^uint32_t(int x, int y) { return 0xff802040; });
}

/* an app's screen: a surface of 750 x 1624 in rows of 3072 bytes, drawn on and read by its address, then 60 times over for the time */
static void test_app_screen(void)
{
	g_step = "an app's screen (rows of 3072 bytes)";
	const int wide = 750, high = 1624, row = 3072;
	NSDictionary *how = @{ (id)kIOSurfaceWidth: @(wide), (id)kIOSurfaceHeight: @(high), (id)kIOSurfaceBytesPerElement: @4,
			       (id)kIOSurfaceBytesPerRow: @(row), (id)kIOSurfacePixelFormat: @((uint32_t)'BGRA') };
	IOSurfaceRef screen = IOSurfaceCreate((__bridge CFDictionaryRef)how);
	if (!screen)
		return verdict(NO, @"no surface");
	MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:wide height:high mipmapped:NO];
	d.usage = MTLTextureUsageRenderTarget;
	d.storageMode = MTLStorageModeShared;
	id<MTLTexture> t = [dev newTextureWithDescriptor:d iosurface:screen plane:0];
	id<MTLRenderPipelineState> ps = flat(@"flat_fragment");
	if (!t || !ps) {
		CFRelease(screen);
		return verdict(NO, @"no texture over it, or no pipeline");
	}
	double begun = 0;
	for (int n = 0; n < 61; n++) @autoreleasepool {
		if (n == 1)
			begun = now();
		id<MTLCommandBuffer> cb = [queue commandBuffer];
		id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass_into(t, nil, 0)];
		[e setRenderPipelineState:ps];
		quad(e, -1, -1, 0, 1, 0.5f, RED);
		quad(e, 0, -1, 1, 0, 0.5f, GREEN);
		[e endEncoding];
		if (!done(cb))
			break;
	}
	const double each = (now() - begun) / 60;
	int bad = 0;
	IOSurfaceLock(screen, kIOSurfaceLockReadOnly, NULL);
	const uint8_t *base = IOSurfaceGetBaseAddress(screen);
	const size_t rows = IOSurfaceGetBytesPerRow(screen);
	for (int y = 0; y < high; y++)
		for (int x = 0; x < wide; x++)
			bad += *(const uint32_t *)(base + y * rows + x * 4) != (x < wide / 2 ? 0xffff0000 : y >= high / 2 ? 0xff00ff00 : 0xff000000);
	IOSurfaceUnlock(screen, kIOSurfaceLockReadOnly, NULL);
	CFRelease(screen);
	verdict(bad == 0, [NSString stringWithFormat:@"%d pixels differ; rows of %zu bytes; a frame of two draws, begun and waited for, %.2f ms", bad,
			   rows, each * 1000]);
}

/* in a process of its own (child_with) */
static void test_source(void)
{
	g_step = "a shader from its source";
	NSString *text = @"#include <metal_stdlib>\nusing namespace metal;\n"
			  "struct Out { float4 position [[position]]; };\n"
			  "vertex Out source_vertex(uint vid [[vertex_id]]) {\n"
			  "  Out o; o.position = float4(vid & 1 ? 3 : -1, vid & 2 ? 3 : -1, 0.5, 1); return o; }\n"
			  "fragment float4 source_fragment(Out in [[stage_in]]) {\n"
			  "  return in.position.x < SPLIT ? float4(1, 0.5, 0, 1) : float4(0, 0, 1, 1); }\n";
	MTLCompileOptions *o = [MTLCompileOptions new];
	o.preprocessorMacros = @{ @"SPLIT": @16 };
	NSError *err = nil;
	const double t0 = now();
	id<MTLLibrary> made = [dev newLibraryWithSource:text options:o error:&err];
	const double ms = (now() - t0) * 1000;
	if (!made)
		return verdict(NO, [NSString stringWithFormat:@"no library after %.0f ms: %@", ms, err.localizedDescription]);
	say(@"compiled in %.0f ms: %@", ms, [made.functionNames componentsJoinedByString:@", "]);
	id<MTLLibrary> was = lib;
	lib = made;
	id<MTLRenderPipelineState> ps = pipeline(@"source_vertex", @"source_fragment", MTLPixelFormatBGRA8Unorm, MTLPixelFormatInvalid, 1, NO, nil);
	lib = was;
	if (!ps)
		return verdict(NO, @"no pipeline of it");
	id<MTLTexture> t = target();
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass_into(t, nil, 0)];
	[e setRenderPipelineState:ps];
	[e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
	[e endEncoding];
	if (done(cb))
		compare(t, 1, ^uint32_t(int x, int y) { return x < 16 ? 0xffff8000 : 0xff0000ff; });
}

/* Core Image, in a process of its own too: a colour through two filters into a texture, as an app's photo edit or Messages' icons. Its
 * kernels are stitched of its own libraries' functions by the system's compiler (round 93: Messages ended at the first step) */
static void test_core_image(void)
{
	g_step = "Core Image";
	const double t0 = now();
	CIContext *context = [CIContext contextWithMTLDevice:dev];
	if (!context)
		return verdict(NO, @"no context");
	const CGRect all = CGRectMake(0, 0, SIZE, SIZE);
	CIImage *image = [[CIImage imageWithColor:[CIColor colorWithRed:0.8 green:0.2 blue:0.1]] imageByCroppingToRect:all];
	image = [image imageByApplyingFilter:@"CIColorControls" withInputParameters:@{ kCIInputSaturationKey: @1.2 }];
	image = [[[image imageByClampingToExtent] imageByApplyingFilter:@"CIGaussianBlur" withInputParameters:@{ kCIInputRadiusKey: @2 }]
		 imageByCroppingToRect:all];
	MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:SIZE height:SIZE mipmapped:NO];
	d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
	id<MTLTexture> t = [dev newTextureWithDescriptor:d];
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
	[context render:image toMTLTexture:t commandBuffer:cb bounds:all colorSpace:space];
	CGColorSpaceRelease(space);
	if (!done(cb))
		return;
	uint8_t px[4] = { 0 };
	[t getBytes:px bytesPerRow:SIZE * 4 fromRegion:MTLRegionMake2D(SIZE / 2, SIZE / 2, 1, 1) mipmapLevel:0];
	verdict(px[2] > 150 && px[1] < 120 && px[0] < 120, [NSString stringWithFormat:@"red %d green %d blue %d alpha %d after %.0f ms", px[2], px[1],
							     px[0], px[3], (now() - t0) * 1000]);
}

/* A Core Image kernel of an app's own, from its source: Core Image puts its header before it, has it compiled, asks what the function
 * takes and returns, and stitches it. Red and blue change places */
static void test_core_image_kernel(void)
{
	g_step = "a Core Image kernel of our own";
	const double t0 = now();
	NSString *text = @"#include <CoreImage/CoreImage.h>\n"
			  "using namespace metal;\n"
			  "[[ stitchable ]] half4 changed(coreimage::sample_h s, float green) { return half4(s.b, s.g * green, s.r, s.a); }\n";
	NSError *err = nil;
	NSArray<CIKernel *> *kernels = [CIKernel kernelsWithMetalString:text error:&err];
	if (!kernels.count)
		return verdict(NO, [NSString stringWithFormat:@"no kernel after %.0f ms: %@", (now() - t0) * 1000, err]);
	const CGRect all = CGRectMake(0, 0, SIZE, SIZE);
	CIImage *image = [[CIImage imageWithColor:[CIColor colorWithRed:0.8 green:0.6 blue:0.1]] imageByCroppingToRect:all];
	CIKernel *kernel = kernels[0];
	image = [kernel isKindOfClass:[CIColorKernel class]] ? [(CIColorKernel *)kernel applyWithExtent:all arguments:@[ image, @0.0 ]]
		: [kernel applyWithExtent:all roiCallback:^CGRect(int index, CGRect rect) { return rect; } arguments:@[ image, @0.0 ]];
	if (!image)
		return verdict(NO, [NSString stringWithFormat:@"%@ (%s) makes no image", kernel, object_getClassName(kernel)]);
	MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:SIZE height:SIZE mipmapped:NO];
	d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
	id<MTLTexture> t = [dev newTextureWithDescriptor:d];
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
	[[CIContext contextWithMTLDevice:dev] render:image toMTLTexture:t commandBuffer:cb bounds:all colorSpace:space];
	CGColorSpaceRelease(space);
	if (!done(cb))
		return;
	uint8_t px[4] = { 0 };
	[t getBytes:px bytesPerRow:SIZE * 4 fromRegion:MTLRegionMake2D(SIZE / 2, SIZE / 2, 1, 1) mipmapLevel:0];
	verdict(px[0] > 190 && px[1] < 10 && px[2] < 40, [NSString stringWithFormat:@"%@: red %d green %d blue %d alpha %d after %.0f ms", kernel.name, px[2],
							  px[1], px[0], px[3], (now() - t0) * 1000]);
}

/* ---- the scene ---- */

#define WIDE 750
#define HIGH 1670
#define CRATES 600
#define FRAMES 240
#define FIRST 30                                  /* frames not counted: pipelines, first uses */

typedef struct {
	simd_float4x4 view, light;
	simd_float4 sun, eye;
	float time, pad[3];
} Scene;

typedef struct {
	simd_float4x4 model;
	simd_float4 tint;
} Thing;

static simd_float4x4 look_at(simd_float3 eye, simd_float3 to)
{
	const simd_float3 z = simd_normalize(eye - to), x = simd_normalize(simd_cross((simd_float3){ 0, 1, 0 }, z)), y = simd_cross(z, x);
	return (simd_float4x4){ { { x.x, y.x, z.x, 0 }, { x.y, y.y, z.y, 0 }, { x.z, y.z, z.z, 0 },
				  { -simd_dot(x, eye), -simd_dot(y, eye), -simd_dot(z, eye), 1 } } };
}

static simd_float4x4 perspective(float up, float aspect, float near, float far)
{
	const float f = 1 / tanf(up / 2);
	return (simd_float4x4){ { { f / aspect, 0, 0, 0 }, { 0, f, 0, 0 }, { 0, 0, far / (near - far), -1 }, { 0, 0, near * far / (near - far), 0 } } };
}

static simd_float4x4 box_view(float half, float far)
{
	return (simd_float4x4){ { { 1 / half, 0, 0, 0 }, { 0, 1 / half, 0, 0 }, { 0, 0, -1 / far, 0 }, { 0, 0, 0, 1 } } };
}

static simd_float4x4 placed(simd_float3 at, float turn, float size)
{
	const float c = cosf(turn) * size, s = sinf(turn) * size;
	return (simd_float4x4){ { { c, 0, -s, 0 }, { 0, size, 0, 0 }, { s, 0, c, 0 }, { at.x, at.y, at.z, 1 } } };
}

static void picture_out(id<MTLTexture> t)
{
	uint8_t *p = malloc(WIDE * HIGH * 4);
	const int w = WIDE / 4, h = HIGH / 4;
	NSMutableData *ppm = [[NSString stringWithFormat:@"P6\n%d %d\n255\n", w, h] dataUsingEncoding:NSASCIIStringEncoding].mutableCopy;
	long sky = 0, dark = 0;
	[t getBytes:p bytesPerRow:WIDE * 4 fromRegion:MTLRegionMake2D(0, 0, WIDE, HIGH) mipmapLevel:0];
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			int sum[3] = { 0 };
			for (int i = 0; i < 16; i++)
				for (int c = 0; c < 3; c++)
					sum[c] += p[((y * 4 + i / 4) * WIDE + x * 4 + i % 4) * 4 + 2 - c];
			const uint8_t rgb[3] = { sum[0] / 16, sum[1] / 16, sum[2] / 16 };
			sky += rgb[2] > rgb[0] + 30;
			dark += rgb[0] + rgb[1] + rgb[2] < 12;
			[ppm appendBytes:rgb length:3];
		}
	[[ppm base64EncodedDataWithOptions:NSDataBase64Encoding76CharacterLineLength | NSDataBase64EncodingEndLineWithLineFeed]
		writeToFile:@"/var/tmp/sweetmtl3d-picture.txt" atomically:NO];
	free(p);
	const double all = w * h;
	verdict(sky > all * 0.05 && sky < all * 0.9 && dark < all * 0.05,
		[NSString stringWithFormat:@"the last picture: %.0f %% of it sky, %.1f %% black", 100 * sky / all, 100 * dark / all]);
}

static void scene(void)
{
	g_step = "the scene, getting ready";
	MTLVertexDescriptor *vd = [MTLVertexDescriptor vertexDescriptor];
	vd.attributes[0].format = vd.attributes[1].format = MTLVertexFormatFloat3;
	vd.attributes[1].offset = 12;
	vd.attributes[2].format = MTLVertexFormatFloat2;
	vd.attributes[2].offset = 24;
	vd.layouts[0].stride = 32;
	const MTLPixelFormat C = MTLPixelFormatBGRA8Unorm, Z = MTLPixelFormatDepth32Float;
	const double p0 = now();
	id<MTLRenderPipelineState> crate = pipeline(@"thing_vertex", @"lit_fragment", C, Z, 1, NO, vd);
	id<MTLRenderPipelineState> shadow = pipeline(@"shadow_vertex", nil, MTLPixelFormatInvalid, Z, 1, NO, vd);
	id<MTLRenderPipelineState> ground = pipeline(@"ground_vertex", @"lit_fragment", C, Z, 1, NO, nil);
	id<MTLRenderPipelineState> sky = pipeline(@"sky_vertex", @"flat_fragment", C, Z, 1, NO, nil);
	id<MTLRenderPipelineState> spark = pipeline(@"spark_vertex", @"spark_fragment", C, Z, 1, YES, nil);
	const double pipelines_ms = (now() - p0) * 1000;
	if (!crate || !shadow || !ground || !sky || !spark)
		return verdict(NO, @"no pipeline");

	/* a crate: six faces of four corners */
	float v[24][8];
	uint16_t index[36];
	for (int f = 0; f < 6; f++) {
		const int axis = f / 2, side = f % 2 ? -1 : 1;
		for (int i = 0; i < 4; i++) {
			const float a = i & 1 ? 1 : -1, b = i & 2 ? 1 : -1;
			float *o = v[f * 4 + i];
			memset(o, 0, sizeof(v[0]));
			o[axis] = side;
			o[(axis + 1) % 3] = a * side;
			o[(axis + 2) % 3] = b;
			o[3 + axis] = side;
			o[6] = (a + 1) / 2;
			o[7] = (b + 1) / 2;
		}
		const int corners[6] = { 0, 1, 2, 1, 3, 2 };
		for (int i = 0; i < 6; i++)
			index[f * 6 + i] = f * 4 + corners[i];
	}
	id<MTLBuffer> vb = [dev newBufferWithBytes:v length:sizeof(v) options:MTLResourceStorageModeShared];
	id<MTLBuffer> ib = [dev newBufferWithBytes:index length:sizeof(index) options:MTLResourceStorageModeShared];

	/* planks, 256 x 256 with all levels */
	MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:C width:256 height:256 mipmapped:YES];
	d.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget;
	id<MTLTexture> wood = [dev newTextureWithDescriptor:d];
	uint32_t *p = malloc(256 * 256 * 4);
	for (int y = 0; y < 256; y++)
		for (int x = 0; x < 256; x++) {
			const BOOL edge = x < 14 || y < 14 || x > 241 || y > 241 || x % 48 < 3;
			const int g = (edge ? 120 : 200) + (x * 7 + y * y / 9) % 40;
			p[y * 256 + x] = 0xff000000 | (uint32_t)g << 16 | (uint32_t)(g * 8 / 10) << 8 | (uint32_t)(g * 6 / 10);
		}
	[wood replaceRegion:MTLRegionMake2D(0, 0, 256, 256) mipmapLevel:0 withBytes:p bytesPerRow:1024];
	free(p);
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	id<MTLBlitCommandEncoder> b = [cb blitCommandEncoder];
	[b generateMipmapsForTexture:wood];
	[b endEncoding];
	if (!done(cb))
		return;

	d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:C width:WIDE height:HIGH mipmapped:NO];
	d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
	id<MTLTexture> screen[3];
	for (int i = 0; i < 3; i++)
		screen[i] = [dev newTextureWithDescriptor:d];
	d.pixelFormat = Z;
	d.storageMode = MTLStorageModePrivate;
	d.usage = MTLTextureUsageRenderTarget;
	id<MTLTexture> depth = [dev newTextureWithDescriptor:d];
	d.width = d.height = 1024;
	d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
	id<MTLTexture> shadows = [dev newTextureWithDescriptor:d];
	id<MTLSamplerState> soft = sampler(MTLSamplerMinMagFilterLinear, YES, NO, NO), less = sampler(MTLSamplerMinMagFilterLinear, NO, YES, NO);
	id<MTLDepthStencilState> nearer = depth_state(MTLCompareFunctionLessEqual, YES), look = depth_state(MTLCompareFunctionLessEqual, NO);

	Thing *things = calloc(CRATES, sizeof(Thing));
	const simd_float4 sun = { 0.42f, 0.78f, 0.46f, 0 };
	const simd_float4x4 light = simd_mul(box_view(22, 60), look_at(sun.xyz * 30, (simd_float3){ 0, 0, 0 }));
	const simd_float4x4 lens = perspective(1.05f, (float)WIDE / HIGH, 0.2f, 60);
	const BOOL timed = [cb respondsToSelector:@selector(GPUEndTime)] && [cb respondsToSelector:@selector(GPUStartTime)];
	dispatch_semaphore_t free_ = dispatch_semaphore_create(3);
	__block double gpu = 0, gpu_worst = 0;
	__block int failed = 0;
	double cpu = 0, begun = 0, last = 0, worst = 0;

	g_step = "the scene";
	for (int n = 0; n < FRAMES; n++) @autoreleasepool {
		dispatch_semaphore_wait(free_, DISPATCH_TIME_FOREVER);
		const double t0 = now();
		if (n == FIRST)
			begun = t0;
		else if (n > FIRST && t0 - last > worst)
			worst = t0 - last;
		last = t0;
		const float time = n / 60.0f, turn = time * 0.35f;
		const simd_float3 eye = { sinf(turn) * 13, 5.5f + sinf(time), cosf(turn) * 13 };
		Scene s = { .view = simd_mul(lens, look_at(eye, (simd_float3){ 0, 1, 0 })), .light = light, .sun = sun,
			    .eye = simd_make_float4(eye, 1), .time = time };
		for (int i = 0; i < CRATES; i++) {
			const float a = i * 2.399963f, r = 1.5f + 0.72f * sqrtf(i), up = (i * 7) % 5 == 0 ? 1.2f + sinf(time * 2 + i) : 0;
			things[i].model = placed((simd_float3){ cosf(a) * r, up, sinf(a) * r }, a + time * (i % 3), 0.22f + 0.02f * (i % 9));
			things[i].tint = (simd_float4){ 0.6f + 0.4f * sinf(i), 0.6f + 0.4f * sinf(i * 1.7f + 2), 0.6f + 0.4f * sinf(i * 2.3f + 4), 1 };
		}
		cb = [queue commandBuffer];
		id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass_into(nil, shadows, 1)];
		[e setRenderPipelineState:shadow];
		[e setDepthStencilState:nearer];
		[e setVertexBuffer:vb offset:0 atIndex:0];
		[e setVertexBytes:&s length:sizeof(s) atIndex:1];
		for (int i = 0; i < CRATES; i++) {
			[e setVertexBytes:&things[i] length:sizeof(Thing) atIndex:2];
			[e drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:36 indexType:MTLIndexTypeUInt16 indexBuffer:ib indexBufferOffset:0];
		}
		[e endEncoding];

		MTLRenderPassDescriptor *pass = pass_into(screen[n % 3], depth, 1);
		pass.depthAttachment.storeAction = MTLStoreActionDontCare;
		e = [cb renderCommandEncoderWithDescriptor:pass];
		[e setDepthStencilState:nearer];
		[e setVertexBuffer:vb offset:0 atIndex:0];
		[e setVertexBytes:&s length:sizeof(s) atIndex:1];
		[e setFragmentBytes:&s length:sizeof(s) atIndex:1];
		[e setFragmentTexture:wood atIndex:0];
		[e setFragmentTexture:shadows atIndex:1];
		[e setFragmentSamplerState:soft atIndex:0];
		[e setFragmentSamplerState:less atIndex:1];
		[e setRenderPipelineState:crate];
		for (int i = 0; i < CRATES; i++) {
			[e setVertexBytes:&things[i] length:sizeof(Thing) atIndex:2];
			[e drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:36 indexType:MTLIndexTypeUInt16 indexBuffer:ib indexBufferOffset:0];
		}
		[e setRenderPipelineState:ground];
		[e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:128 * 128 * 6];
		[e setDepthStencilState:look];
		[e setRenderPipelineState:sky];
		[e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6];
		[e setRenderPipelineState:spark];
		[e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6 instanceCount:2000];
		[e endEncoding];
		[cb addCompletedHandler:^(id<MTLCommandBuffer> c) {
			const double took = timed ? c.GPUEndTime - c.GPUStartTime : 0;
			if (c.status != MTLCommandBufferStatusCompleted)
				failed++;
			if (n >= FIRST) {
				gpu += took;
				gpu_worst = MAX(gpu_worst, took);
			}
			dispatch_semaphore_signal(free_);
		}];
		[cb commit];
		if (n >= FIRST)
			cpu += now() - t0;
	}
	for (int i = 0; i < 3; i++)
		dispatch_semaphore_wait(free_, DISPATCH_TIME_FOREVER);
	const double each = (now() - begun) / (FRAMES - FIRST);
	for (int i = 0; i < 3; i++)
		dispatch_semaphore_signal(free_);         /* (a semaphore let go below the number it was made with aborts) */
	free(things);
	say(@"the scene: %dx%d, %d draws a frame, %d triangles, pipelines in %.0f ms", WIDE, HIGH, 2 * CRATES + 3,
	    2 * CRATES * 12 + 128 * 128 * 2 + 2 + 4000, pipelines_ms);
	verdict(failed == 0, [NSString stringWithFormat:@"%.1f frames a second (%.1f ms each, the worst %.1f); the processor %.1f ms a frame, the GPU "
			      "%.1f (the worst %.1f); %d frames failed", 1 / each, each * 1000, worst * 1000, cpu * 1000 / (FRAMES - FIRST),
			      gpu * 1000 / (FRAMES - FIRST), gpu_worst * 1000, failed]);
	void *driver = dlopen("/usr/local/lib/libvulkan_panfrost.dylib", RTLD_NOLOAD | RTLD_LAZY);
	void (*counts)(uint64_t[4]) = driver ? (void (*)(uint64_t[4]))dlsym(driver, "sweet_panvk_index_counts") : NULL;
	if (counts) {
		uint64_t k[4] = { 0 };
		counts(k);
		say(@"draws' indices so far: %llu measured by the processor, %llu remembered, %llu left to the GPU; %llu buffers written late",
		    k[0], k[1], k[2], k[3]);
	}
	picture_out(screen[(FRAMES - 1) % 3]);
	say(@"RESULT %d ok, %d WRONG; the scene at %.1f frames a second", g_ok, g_wrong, 1 / each);
}

static BOOL running(const char *name)
{
	int mib[3] = { CTL_KERN, KERN_PROC, KERN_PROC_ALL };
	size_t size = 0;
	BOOL found = NO;
	if (sysctl(mib, 3, NULL, &size, NULL, 0) != 0 || size == 0)
		return NO;
	size += size / 4;
	struct kinfo_proc *procs = malloc(size);
	if (procs && sysctl(mib, 3, procs, &size, NULL, 0) == 0)
		for (size_t i = 0; i < size / sizeof(struct kinfo_proc) && !found; i++)
			found = strcmp(procs[i].kp_proc.p_comm, name) == 0;
	free(procs);
	return found;
}

/* a test in a process of its own ("1": a shader from its source, "2" and "3": Core Image): a crash there is not this process's, and it is
 * waited for */
static void child_with(const char *number, const char *name)
{
	char path[1024];
	uint32_t size = sizeof(path);
	char *const args[] = { path, NULL };
	pid_t child;
	int status = 0;
	if (_NSGetExecutablePath(path, &size) != 0)
		return;
	setenv("SWEET_MTL3D_SOURCE", number, 1);
	if (posix_spawn(&child, path, NULL, NULL, args, environ) != 0)
		return say(@"%s: no process for it", name);
	alarm(90);
	waitpid(child, &status, 0);
	if (WIFSIGNALED(status))
		say(@"%s: that process ended by signal %d", name, WTERMSIG(status));
}

int main(int argc, char **argv)
{
	char was[64] = "";
	FILE *f = fopen(DONE, "r");
	if (f) {
		fgets(was, sizeof(was), f);
		fclose(f);
	}
	if (argc < 2 && strcmp(was, BUILD) == 0 && !getenv("SWEET_MTL3D_SOURCE"))   /* (any argument: again) */
		return 0;
	/* started by root.cmd, before the interface is up: a copy waits in the background and the boot goes on */
	if (getenv("SWEET_MTL3D_CHILD") == NULL) {
		char path[1024];
		uint32_t size = sizeof(path);
		pid_t child;
		if (_NSGetExecutablePath(path, &size) != 0)
			return 1;
		setenv("SWEET_MTL3D_CHILD", "1", 1);
		/* round 91: it ended with SIGPIPE at its first line. What it says beside its log (the Metal driver does) went into
		 * the pipe of the tool that runs root.cmd, which is gone by then */
		posix_spawn_file_actions_t files;
		posix_spawn_file_actions_init(&files);
		posix_spawn_file_actions_addopen(&files, 0, "/dev/null", O_RDONLY, 0);
		posix_spawn_file_actions_addopen(&files, 1, "/var/tmp/sweetmtl3d-err.log", O_WRONLY | O_CREAT | O_TRUNC, 0644);
		posix_spawn_file_actions_adddup2(&files, 1, 2);
		return posix_spawn(&child, path, &files, NULL, argv, environ) != 0;
	}
	const char *alone = getenv("SWEET_MTL3D_SOURCE");
	const size_t only = alone ? strtoul(alone, NULL, 10) : 0;             /* one of the last three tests, by its number from 1 */
	const BOOL only_source = only >= 1 && only <= 3;
	signal(SIGPIPE, SIG_IGN);
	for (int i = 0; i < 120 && !running("SpringBoard"); i++)
		sleep(1);
	sleep(argc < 2 && !only_source ? 60 : 1);
	@autoreleasepool {
		out = fopen("/var/tmp/sweetmtl3d.log", "a");
		if (!out)
			out = stdout;
		const int signals[] = { SIGALRM, SIGSEGV, SIGBUS, SIGILL, SIGABRT, SIGTRAP };
		for (int i = 0; i < 6; i++)
			signal(signals[i], on_signal);
		alarm(only_source ? 60 : 150);
		/* (written first: a test that brings the phone down is not made at every boot) */
		f = only_source ? NULL : fopen(DONE, "w");
		if (f) {
			fputs(BUILD, f);
			fclose(f);
		}
		time_t wall = time(NULL);
		say(@"start, built %s, %s", BUILD, strtok(ctime(&wall), "\n"));
		dev = MTLCreateSystemDefaultDevice();
		NSError *err = nil;
		lib = [dev newLibraryWithURL:[NSURL fileURLWithPath:@LIB] error:&err];
		queue = [dev newCommandQueue];
		if (!dev || !lib || !queue) {
			say(@"RESULT no device (%@) or no library (%@)", dev.name, err);
			return 1;
		}
		say(@"%@, %s", dev.name, object_getClassName(dev));
		void (^const tests[])(void) = { ^{ test_depth(); }, ^{ test_culling(); }, ^{ test_fetch(); }, ^{ test_mipmaps(); }, ^{ test_shapes(); },
						^{ test_shadow_and_stencil(); }, ^{ test_multisampling(); }, ^{ test_many(); }, ^{ test_steps(); }, ^{ test_blending(); },
						^{ test_counting(); }, ^{ test_arguments(); }, ^{ test_indexed_indirect(); }, ^{ test_moving_indices(); }, ^{ test_parts(); },
						^{ test_swapped(); }, ^{ test_app_screen(); }, ^{ scene(); }, ^{ test_source(); },
						^{ test_core_image(); }, ^{ test_core_image_kernel(); } };
		const size_t all = sizeof(tests) / sizeof(tests[0]);
		for (size_t i = only_source ? all - 4 + only : 0; i < (only_source ? all - 3 + only : all - 3); i++) @autoreleasepool {
			@try {
				tests[i]();
			} @catch (NSException *x) {
				verdict(NO, [NSString stringWithFormat:@"%@: %@", x.name, x.reason]);
			}
		}
		say(@"end%s: %d ok, %d WRONG", only == 1 ? " of the source's process" : only ? " of Core Image's process" : "", g_ok, g_wrong);
		if (!only_source) {
			child_with("1", "a shader from its source");
			child_with("2", "Core Image");
			child_with("3", "a Core Image kernel of our own");
		}
	}
	return 0;
}
