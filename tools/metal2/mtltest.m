/*
 * mtltest: Metal on the Mali-G52 through iOS's own Metal API (docs/METAL-PANVK.md, phase 3).
 * MTLCreateSystemDefaultDevice() goes through Metal.framework, which loads SweetMTLDriver.bundle (the NativeMetal frontend
 * over metal2vulkan over PanVK). Then, all through that device:
 *   compute  scale_add over 4096 floats (out = in * 2 + 1)
 *   render   a 64x64 RGBA8 target cleared blue, the top-left quarter drawn orange, copied to a buffer by a blit
 *   repeat   the same render 100 times, for a first frame-time number
 * Shaders: /usr/local/share/sweet/mtltest.metallib (built from mtltest.metal). Each step logs and goes on after a failure;
 * the last line is "mtltest: RESULT ...". Log: /var/tmp/sweetmtltest.log. Driver log: /var/tmp/sweetmtl2.log.
 *
 * air1 (2026-12-05): one program under three names. "mtltest" gets metal2; "mtltest-air" is in /var/sweet/air.allow and gets
 * HakiOS-MTK's driver (tools/air, its log /var/tmp/sweetair.log); every line starts with the name. Both also run "bench":
 * the CPU a draw and a pass cost (encode + commit, then the GPU and the wait), with 32 bytes of constants set before each
 * draw as CoreAnimation does -- the number that decides the frame rate on this phone. "mtltest-airqc" runs only the
 * QuartzCore check: every function of QuartzCore's own default.metallib made, kernels into compute pipelines, fragments
 * into render pipelines with a vertex function of the library (the one sharing the longest name prefix first).

 * air19: "mtltest-airmrt" runs only the two-colour-attachment tests (mrt_tests: reads and writes of attachment 1, as
 * CoreAnimation's "S1"/"M1" pipelines do), each with every texel compared; "mtltest: RESULT mrt N of 8 failed".
 */
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <objc/runtime.h>
#import <IOSurface/IOSurfaceRef.h>
#include <signal.h>
#include <spawn.h>
#include <mach-o/dyld.h>
#include <sys/sysctl.h>
#include <sys/mman.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#define LIB "/usr/local/share/sweet/mtltest.metallib"

static FILE *out;
extern char **environ;
static const char *volatile g_step = "start";     /* what was being done, for the crash line */

static void say(NSString *fmt, ...) NS_FORMAT_FUNCTION(1, 2);
static void say(NSString *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	NSString *s = [[NSString alloc] initWithFormat:fmt arguments:ap];
	va_end(ap);
	fprintf(out, "[%s %d] %s\n", getprogname(), getpid(), s.UTF8String);
	fflush(out);
}

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static void on_signal(int sig)
{
	fprintf(out, "[%s %d] mtltest: RESULT %s (signal %d) during %s: see the step above\n", getprogname(), getpid(),
		sig == SIGALRM ? "timeout" : "crashed", sig, g_step);
	fflush(out);
	_exit(3);
}

static BOOL wait_ok(id<MTLCommandBuffer> cb, NSString *what, double *ms)
{
	double t0 = now();
	[cb commit];
	[cb waitUntilCompleted];
	if (ms)
		*ms = (now() - t0) * 1000;
	if (cb.status != MTLCommandBufferStatusCompleted) {
		say(@"mtltest: %@: command buffer status %ld, error %@", what, (long)cb.status, cb.error);
		return NO;
	}
	return YES;
}

/* One render of the quad into `target`, copied into `readback` (64 rows of 256 bytes). */
static BOOL render_once(id<MTLDevice> dev, id<MTLCommandQueue> q, id<MTLRenderPipelineState> rps, id<MTLTexture> target,
			id<MTLBuffer> readback, double *ms)
{
	MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
	pass.colorAttachments[0].texture = target;
	pass.colorAttachments[0].loadAction = MTLLoadActionClear;
	pass.colorAttachments[0].storeAction = MTLStoreActionStore;
	pass.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 1, 1);
	id<MTLCommandBuffer> cb = [q commandBuffer];
	id<MTLRenderCommandEncoder> re = [cb renderCommandEncoderWithDescriptor:pass];
	if (!re) {
		say(@"mtltest: render: no render encoder");
		return NO;
	}
	[re setRenderPipelineState:rps];
	[re drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6];
	[re endEncoding];
	if (readback) {
		id<MTLBlitCommandEncoder> be = [cb blitCommandEncoder];
		[be copyFromTexture:target sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
			 sourceSize:MTLSizeMake(64, 64, 1) toBuffer:readback destinationOffset:0 destinationBytesPerRow:256
		   destinationBytesPerImage:256 * 64];
		[be endEncoding];
	}
	return wait_ok(cb, @"render", ms);
}

/* Texels of a 64x64 picture off the expected one: `inside` in the top-left quarter, `outside` elsewhere (bytes in memory order). */
static int wrong_texels(const uint8_t *b, size_t row, const uint8_t inside[4], const uint8_t outside[4], uint32_t *first)
{
	int bad = 0;
	for (int y = 0; y < 64; y++)
		for (int x = 0; x < 64; x++) {
			const uint8_t *t = b + y * row + x * 4;
			const uint8_t *want = x < 32 && y < 32 ? inside : outside;
			if (memcmp(t, want, 4)) {
				if (!bad && first)
					*first = (uint32_t)(t[0] | t[1] << 8 | t[2] << 16 | (uint32_t)t[3] << 24);
				bad++;
			}
		}
	return bad;
}

/* The pages a host import uses: what the CPU wrote goes to memory before the GPU's use, and nothing stale stays after. */
static void flush_lines(void *start, size_t len)
{
	uintptr_t a = (uintptr_t)start & ~(uintptr_t)63, end = (uintptr_t)start + len;
	for (; a < end; a += 64)
		__asm__ volatile("dc civac, %0" :: "r"(a) : "memory");
	__asm__ volatile("dsb sy" ::: "memory");
}

/* air1 bench: what a draw and a pass cost the CPU. Medians of rounds 2-6 (round 1 makes the pipeline's variants). */
typedef struct {
	float origin[2], size[2], color[4];
} BenchQuad;

static double median5(double *v, int n)
{
	for (int i = 1; i < n; i++)
		for (int k = i; k > 0 && v[k] < v[k - 1]; k--) {
			double t = v[k];
			v[k] = v[k - 1];
			v[k - 1] = t;
		}
	return n ? v[n / 2] : 0;
}

static void bench_quad(BenchQuad *q, int i)
{
	q->origin[0] = -1.0f + (float)(i % 16) * 0.12f;
	q->origin[1] = -1.0f + (float)((i / 16) % 16) * 0.12f;
	q->size[0] = q->size[1] = 0.25f;
	q->color[0] = (float)(i % 7) / 7.0f;
	q->color[1] = (float)(i % 5) / 5.0f;
	q->color[2] = (float)(i % 3) / 3.0f;
	q->color[3] = 0.5f;
}

/* `passes` passes of `draws` draws into `target`, in one command buffer; encode+commit and wait in ms */
static BOOL bench_round(id<MTLCommandQueue> q, id<MTLRenderPipelineState> ps, id<MTLTexture> target, int passes, int draws,
			double *encode_ms, double *wait_ms)
{
	const double t0 = now();
	id<MTLCommandBuffer> cb = [q commandBuffer];
	int k = 0;
	for (int p = 0; p < passes; p++) {
		MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
		pass.colorAttachments[0].texture = target;
		pass.colorAttachments[0].loadAction = p == 0 ? MTLLoadActionClear : MTLLoadActionLoad;
		pass.colorAttachments[0].storeAction = MTLStoreActionStore;
		pass.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 1);
		id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass];
		if (!e)
			return NO;
		[e setRenderPipelineState:ps];
		for (int i = 0; i < draws; i++, k++) {
			BenchQuad quad;
			bench_quad(&quad, k);
			[e setVertexBytes:&quad length:sizeof(quad) atIndex:0];
			[e setFragmentBytes:&quad length:sizeof(quad) atIndex:0];
			[e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6];
		}
		[e endEncoding];
	}
	[cb commit];
	const double t1 = now();
	[cb waitUntilCompleted];
	*encode_ms = (t1 - t0) * 1000;
	*wait_ms = (now() - t1) * 1000;
	if (cb.status != MTLCommandBufferStatusCompleted) {
		say(@"mtltest: bench: command buffer status %ld, error %@", (long)cb.status, cb.error);
		return NO;
	}
	return YES;
}

static void bench(id<MTLDevice> dev, id<MTLCommandQueue> q, id<MTLLibrary> lib, double *draw_us, double *pass_us)
{
	g_step = "bench pipeline";
	MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
	d.vertexFunction = [lib newFunctionWithName:@"bench_vertex"];
	d.fragmentFunction = [lib newFunctionWithName:@"bench_fragment"];
	d.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
	d.colorAttachments[0].blendingEnabled = YES;
	d.colorAttachments[0].sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
	d.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
	d.colorAttachments[0].sourceAlphaBlendFactor = MTLBlendFactorOne;
	d.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
	NSError *err = nil;
	id<MTLRenderPipelineState> ps = d.vertexFunction && d.fragmentFunction ? [dev newRenderPipelineStateWithDescriptor:d error:&err] : nil;
	if (!ps) {
		say(@"mtltest: bench: no pipeline (%@)", err ? err : @"bench_vertex/bench_fragment missing from the library");
		return;
	}
	MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:512
										      height:512 mipmapped:NO];
	td.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
	td.storageMode = MTLStorageModePrivate;
	id<MTLTexture> t = [dev newTextureWithDescriptor:td];
	if (!t) {
		say(@"mtltest: bench: no 512x512 target");
		return;
	}
	static const struct { const char *what; int passes, draws; } kinds[] = {
		{ "draws", 1, 300 },    /* the cost of a draw: one pass, many layers */
		{ "passes", 30, 8 },    /* the cost of a pass: CoreAnimation ends one at every blur and mask */
	};
	for (unsigned k = 0; k < 2; k++) {
		double enc[6], wait[6];
		int ok = 0;
		g_step = kinds[k].what;
		for (int r = 0; r < 6; r++) {
			double e, w;
			if (!bench_round(q, ps, t, kinds[k].passes, kinds[k].draws, &e, &w))
				break;
			if (r > 0) {
				enc[ok] = e;
				wait[ok] = w;
				ok++;
			}
		}
		if (ok < 5) {
			say(@"mtltest: bench %s: stopped after %d rounds", kinds[k].what, ok);
			continue;
		}
		const double e = median5(enc, ok), w = median5(wait, ok);
		const double per = kinds[k].passes == 1 ? e * 1000 / kinds[k].draws : e * 1000 / kinds[k].passes;
		say(@"mtltest: bench %s: %d pass(es) of %d draws: encode+commit %.2f ms (%.1f us a %s), then GPU and wait %.2f ms "
		    @"(median of %d)", kinds[k].what, kinds[k].passes, kinds[k].draws, e, per, kinds[k].passes == 1 ? "draw" : "pass", w, ok);
		if (k == 0)
			*draw_us = per;
		else
			*pass_us = per;
	}
}

/* air1: QuartzCore's own shaders through this device (mtltest-airqc), at most ~200 s */
static NSString *cut(NSString *text, NSUInteger n)
{
	return text.length > n ? [[text substringToIndex:n] stringByAppendingString:@"..."] : (text ? text : @"(no reason)");
}

static size_t common_prefix(NSString *a, NSString *b)
{
	const size_t n = MIN(a.length, b.length);
	size_t i = 0;
	while (i < n && [a characterAtIndex:i] == [b characterAtIndex:i])
		i++;
	return i;
}

static void quartzcore_check(id<MTLDevice> dev)
{
	NSString *path = @"/System/Library/Frameworks/QuartzCore.framework/default.metallib";
	NSError *err = nil;
	const double t0 = now();
	g_step = "qc library";
	id<MTLLibrary> lib = [dev newLibraryWithURL:[NSURL fileURLWithPath:path] error:&err];
	say(@"mtltest: qc: %@: %@ in %.0f ms", path, lib ? @"loaded" : err, (now() - t0) * 1000);
	if (!lib) {
		say(@"mtltest: qc RESULT no library");
		return;
	}
	NSArray<NSString *> *names = [lib.functionNames sortedArrayUsingSelector:@selector(compare:)];
	NSMutableArray<id<MTLFunction>> *verts = [NSMutableArray new], *frags = [NSMutableArray new], *kerns = [NSMutableArray new];
	unsigned nofn = 0, other = 0;
	g_step = "qc functions";
	for (NSString *name in names) {
		id<MTLFunction> f = nil;
		@try {
			f = [lib newFunctionWithName:name];
		} @catch (NSException *x) {
			say(@"mtltest: qc: %@: exception %@", name, x.reason);
		}
		if (!f) {
			if (++nofn <= 10)
				say(@"mtltest: qc: no function %@", name);
			continue;
		}
		switch (f.functionType) {
		case MTLFunctionTypeVertex: [verts addObject:f]; break;
		case MTLFunctionTypeFragment: [frags addObject:f]; break;
		case MTLFunctionTypeKernel: [kerns addObject:f]; break;
		default: other++; break;
		}
	}
	say(@"mtltest: qc: %lu functions: %lu vertex, %lu fragment, %lu kernel, %u other, %u not made (%.1f s)",
	    (unsigned long)names.count, (unsigned long)verts.count, (unsigned long)frags.count, (unsigned long)kerns.count, other, nofn,
	    now() - t0);
	unsigned kok = 0, kbad = 0, fok = 0, fbad = 0, fleft = 0;
	for (id<MTLFunction> k in kerns) {
		g_step = k.name.UTF8String;
		id<MTLComputePipelineState> cps = nil;
		err = nil;
		@try {
			cps = [dev newComputePipelineStateWithFunction:k error:&err];
		} @catch (NSException *x) {
			say(@"mtltest: qc: kernel %@: exception %@", k.name, x.reason);
		}
		if (cps) {
			kok++;
		} else {
			kbad++;
			say(@"mtltest: qc: kernel %@ refused: %@", k.name, cut(err.localizedDescription, 160));
		}
	}
	for (id<MTLFunction> f in frags) {
		if (now() - t0 > 200) {
			fleft++;
			continue;
		}
		NSArray<id<MTLFunction>> *order = [verts sortedArrayUsingComparator:^NSComparisonResult(id<MTLFunction> a, id<MTLFunction> b) {
			const size_t pa = common_prefix(a.name, f.name), pb = common_prefix(b.name, f.name);
			return pa > pb ? NSOrderedAscending : pa < pb ? NSOrderedDescending : [a.name compare:b.name];
		}];
		BOOL made = NO;
		NSString *why = @"no vertex function";
		for (NSUInteger i = 0; i < order.count && i < 3 && !made; i++) {
			MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
			d.vertexFunction = order[i];
			d.fragmentFunction = f;
			d.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
			g_step = f.name.UTF8String;
			err = nil;
			@try {
				made = [dev newRenderPipelineStateWithDescriptor:d error:&err] != nil;
			} @catch (NSException *x) {
				err = nil;
				why = [NSString stringWithFormat:@"exception %@", x.reason];
			}
			if (!made && err)
				why = [NSString stringWithFormat:@"with %@: %@", order[i].name, err.localizedDescription];
		}
		if (made) {
			fok++;
		} else {
			fbad++;
			say(@"mtltest: qc: fragment %@ refused: %@", f.name, cut(why, 200));
		}
	}
	g_step = "qc done";
	say(@"mtltest: qc RESULT: kernels %u of %u, fragments %u of %u (%u not tried: time), %lu vertex functions, %.0f s",
	    kok, kok + kbad, fok, fok + fbad, fleft, (unsigned long)verts.count, now() - t0);
}

/* air2: is a process of that name running? */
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

/*
 * air19 (mtltest-airmrt): two colour attachments, as CoreAnimation's passes have them on this phone -- its "A2"
 * pipelines draw a group or a mask into attachment 1 ("S1") and read it back into attachment 0 ("M1"), and Control
 * Center's glyphs and the widgets' battery ring, which go that way, are missing. Each test is one command buffer over two
 * 16x16 BGRA8 targets, both read back by a blit; every texel is compared with what Metal says it must be (2 off allowed).
 */
static id<MTLRenderPipelineState> mrt_pipe(id<MTLDevice> dev, id<MTLLibrary> lib, NSString *frag, MTLColorWriteMask mask0,
					   MTLColorWriteMask mask1, BOOL blend0, BOOL blend1)
{
	MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
	d.vertexFunction = [lib newFunctionWithName:@"full_vertex"];
	d.fragmentFunction = [lib newFunctionWithName:frag];
	for (NSUInteger i = 0; i < 2; i++) {
		MTLRenderPipelineColorAttachmentDescriptor *a = d.colorAttachments[i];
		a.pixelFormat = MTLPixelFormatBGRA8Unorm;
		a.writeMask = i ? mask1 : mask0;
		if (i ? blend1 : blend0) {     /* premultiplied source-over */
			a.blendingEnabled = YES;
			a.sourceRGBBlendFactor = MTLBlendFactorOne;
			a.destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
			a.sourceAlphaBlendFactor = MTLBlendFactorOne;
			a.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
		}
	}
	NSError *err = nil;
	id<MTLRenderPipelineState> ps =
	    d.vertexFunction && d.fragmentFunction ? [dev newRenderPipelineStateWithDescriptor:d error:&err] : nil;
	if (!ps)
		say(@"mtltest: mrt: no pipeline for %@ (%@)", frag, err ? (id)err : @"function missing from the library");
	return ps;
}

/* one pass over t0 and t1: an attachment with a colour is cleared to it, one without is loaded; the pipelines in order */
static BOOL mrt_pass(id<MTLCommandBuffer> cb, id<MTLTexture> t0, id<MTLTexture> t1, const double *clear0, const double *clear1,
		     NSArray *pipes)
{
	MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
	for (NSUInteger i = 0; i < 2; i++) {
		const double *c = i ? clear1 : clear0;
		pass.colorAttachments[i].texture = i ? t1 : t0;
		pass.colorAttachments[i].loadAction = c ? MTLLoadActionClear : MTLLoadActionLoad;
		pass.colorAttachments[i].storeAction = MTLStoreActionStore;
		if (c)
			pass.colorAttachments[i].clearColor = MTLClearColorMake(c[0], c[1], c[2], c[3]);
	}
	id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass];
	if (!e)
		return NO;
	for (id<MTLRenderPipelineState> p in pipes) {
		[e setRenderPipelineState:p];
		[e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
	}
	[e endEncoding];
	return YES;
}

static NSString *mrt_bgra(const uint8_t *p)
{
	return p ? [NSString stringWithFormat:@"%u %u %u %u", p[0], p[1], p[2], p[3]] : @"-";
}

/* one test: `encode` makes its passes, both targets are read back, every texel compared; returns 1 for a failure */
static int mrt_run(id<MTLCommandQueue> q, id<MTLTexture> t0, id<MTLTexture> t1, id<MTLBuffer> rb, const char *name,
		   BOOL (^encode)(id<MTLCommandBuffer>), const uint8_t *want0, const uint8_t *want1)
{
	g_step = name;
	memset(rb.contents, 0x5a, rb.length);
	id<MTLCommandBuffer> cb = [q commandBuffer];
	if (!encode(cb)) {
		say(@"mtltest: mrt %s: no render encoder", name);
		return 1;
	}
	for (NSUInteger i = 0; i < 2; i++) {
		id<MTLBlitCommandEncoder> be = [cb blitCommandEncoder];
		[be copyFromTexture:i ? t1 : t0 sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
			 sourceSize:MTLSizeMake(16, 16, 1) toBuffer:rb destinationOffset:i * 1024 destinationBytesPerRow:64
		   destinationBytesPerImage:1024];
		[be endEncoding];
	}
	if (!wait_ok(cb, [NSString stringWithFormat:@"mrt %s", name], NULL))
		return 1;
	const uint8_t *px = rb.contents;
	int wrong[2] = { 0, 0 };
	for (int i = 0; i < 2; i++) {
		const uint8_t *want = i ? want1 : want0;
		for (int t = 0; want && t < 256; t++)
			for (int c = 0; c < 4; c++)
				if (abs((int)px[i * 1024 + t * 4 + c] - (int)want[c]) > 2) {
					wrong[i]++;
					break;
				}
	}
	const uint8_t *mid0 = px + 8 * 64 + 8 * 4, *mid1 = px + 1024 + 8 * 64 + 8 * 4;
	say(@"mtltest: mrt %s: attachment 0 BGRA %@ (%d of 256 wrong), attachment 1 BGRA %@ (%d of 256 wrong); want %@ / %@: %s",
	    name, mrt_bgra(mid0), wrong[0], mrt_bgra(mid1), wrong[1], mrt_bgra(want0), mrt_bgra(want1),
	    wrong[0] || wrong[1] ? "FAIL" : "PASS");
	return wrong[0] || wrong[1] ? 1 : 0;
}

/* the tests; the number that failed, or -1 when they could not run */
static int mrt_tests(id<MTLDevice> dev, id<MTLCommandQueue> q, id<MTLLibrary> lib)
{
	g_step = "mrt pipelines";
	const MTLColorWriteMask all = MTLColorWriteMaskAll, none = MTLColorWriteMaskNone;
	id<MTLRenderPipelineState> both = mrt_pipe(dev, lib, @"mrt_write_both", all, all, NO, NO);
	id<MTLRenderPipelineState> read1 = mrt_pipe(dev, lib, @"mrt_read1", all, none, NO, NO);
	id<MTLRenderPipelineState> read1h = mrt_pipe(dev, lib, @"mrt_read1_half", all, none, NO, NO);
	id<MTLRenderPipelineState> read1sov = mrt_pipe(dev, lib, @"mrt_read1", all, none, YES, NO);
	id<MTLRenderPipelineState> copy01 = mrt_pipe(dev, lib, @"mrt_copy01", none, all, NO, NO);
	id<MTLRenderPipelineState> write1 = mrt_pipe(dev, lib, @"mrt_write1", none, all, NO, NO);
	id<MTLRenderPipelineState> write1sov = mrt_pipe(dev, lib, @"mrt_write1", none, all, NO, YES);
	id<MTLRenderPipelineState> mask = mrt_pipe(dev, lib, @"mrt_mask", all, none, NO, NO);
	if (!both || !read1 || !read1h || !read1sov || !copy01 || !write1 || !write1sov || !mask)
		return -1;
	MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:16
										      height:16 mipmapped:NO];
	td.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
	td.storageMode = MTLStorageModePrivate;
	id<MTLTexture> t0 = [dev newTextureWithDescriptor:td];
	id<MTLTexture> t1 = [dev newTextureWithDescriptor:td];
	id<MTLBuffer> rb = [dev newBufferWithLength:2048 options:MTLResourceStorageModeShared];
	if (!t0 || !t1 || !rb) {
		say(@"mtltest: mrt: no targets");
		return -1;
	}
	static const double blue[4] = { 0, 0, 1, 1 }, red[4] = { 1, 0, 0, 1 }, zero[4] = { 0, 0, 0, 0 }, white[4] = { 1, 1, 1, 1 };
	/* BGRA bytes */
	static const uint8_t B_RED[4] = { 0, 0, 255, 255 }, B_GREEN[4] = { 0, 255, 0, 255 }, B_BLUE[4] = { 255, 0, 0, 255 };
	static const uint8_t B_CYAN_HALF[4] = { 128, 128, 0, 128 };     /* (0, 0.5, 0.5, 0.5) */
	static const uint8_t B_OVER_WHITE[4] = { 255, 255, 128, 255 };  /* (0, .5, .5, .5) over white: (.5, 1, 1, 1) */
	static const uint8_t B_RED_HALF[4] = { 0, 0, 128, 128 };        /* red x 0.5 */
	static const uint8_t B_OVER_BLUE[4] = { 255, 128, 0, 255 };     /* (0, .5, .5, .5) over blue: (0, .5, 1, 1) */
	int failed = 0;

	failed += mrt_run(q, t0, t1, rb, "1 both written", ^BOOL(id<MTLCommandBuffer> cb) {
		return mrt_pass(cb, t0, t1, blue, zero, @[ both ]);
	}, B_RED, B_GREEN);
	failed += mrt_run(q, t0, t1, rb, "2 attachment 1 read in its pass", ^BOOL(id<MTLCommandBuffer> cb) {
		return mrt_pass(cb, t0, t1, blue, zero, @[ both, read1 ]);
	}, B_GREEN, B_GREEN);
	failed += mrt_run(q, t0, t1, rb, "3 attachment 1 read after a load", ^BOOL(id<MTLCommandBuffer> cb) {
		return mrt_pass(cb, t0, t1, blue, zero, @[ both ]) && mrt_pass(cb, t0, t1, NULL, NULL, @[ read1 ]);
	}, B_GREEN, B_GREEN);
	failed += mrt_run(q, t0, t1, rb, "4 attachment 1 read as half", ^BOOL(id<MTLCommandBuffer> cb) {
		return mrt_pass(cb, t0, t1, blue, zero, @[ both, read1h ]);
	}, B_GREEN, B_GREEN);
	failed += mrt_run(q, t0, t1, rb, "5 attachment 0 copied into 1", ^BOOL(id<MTLCommandBuffer> cb) {
		return mrt_pass(cb, t0, t1, red, zero, @[ copy01 ]);
	}, B_RED, B_RED);
	failed += mrt_run(q, t0, t1, rb, "6 attachment 1 alone, blended", ^BOOL(id<MTLCommandBuffer> cb) {
		return mrt_pass(cb, t0, t1, blue, white, @[ write1sov ]);
	}, B_BLUE, B_OVER_WHITE);
	failed += mrt_run(q, t0, t1, rb, "7 attachment 1's alpha as a mask", ^BOOL(id<MTLCommandBuffer> cb) {
		return mrt_pass(cb, t0, t1, red, zero, @[ write1, mask ]);
	}, B_RED_HALF, B_CYAN_HALF);
	failed += mrt_run(q, t0, t1, rb, "8 attachment 1 over attachment 0", ^BOOL(id<MTLCommandBuffer> cb) {
		return mrt_pass(cb, t0, t1, blue, zero, @[ write1, read1sov ]);
	}, B_OVER_BLUE, B_CYAN_HALF);
	return failed;
}

int main(void)
{
	/*
	 * air2: root.cmd runs mtltest, mtltest-air and mtltest-airqc before Metal's accelerator is up (air1: "device nil" in
	 * 24 ms, sweetaccel-d started a moment later). Then a copy of this program starts in the background and this one
	 * returns at once, so the boot goes on; the copy waits for sweetaccel-d (at most 4 minutes), then 10 s more
	 * (mtltest-air 40 s, mtltest-airqc 80 s: one after the other, so the benches do not share the GPU), then runs.
	 */
	if (getenv("SWEET_MTLTEST_CHILD") == NULL) {
		char path[1024];
		uint32_t size = sizeof(path);
		pid_t child;
		if (!running("sweetaccel-d") && _NSGetExecutablePath(path, &size) == 0) {
			char *args[] = { path, NULL };
			setenv("SWEET_MTLTEST_CHILD", "1", 1);
			if (posix_spawn(&child, path, NULL, NULL, args, environ) == 0)
				return 0;
			unsetenv("SWEET_MTLTEST_CHILD");
		}
	} else {
		for (int i = 0; i < 240 && !running("sweetaccel-d"); i++)
			sleep(1);
		sleep(strstr(getprogname(), "qc") != NULL ? 80 : strstr(getprogname(), "-air") != NULL ? 40 : 10);
	}
	@autoreleasepool {
		out = fopen("/var/tmp/sweetmtltest.log", "a");
		if (!out)
			out = stdout;
		freopen("/var/tmp/sweetmtltest-stderr.log", "a", stderr);
		signal(SIGALRM, on_signal);
		signal(SIGSEGV, on_signal);
		signal(SIGBUS, on_signal);
		signal(SIGILL, on_signal);
		signal(SIGABRT, on_signal);
		const BOOL qc = strstr(getprogname(), "qc") != NULL;
		alarm(qc ? 280 : 180);
		time_t wall = time(NULL);
		say(@"mtltest: start %s", ctime(&wall));

		double t0 = now();
		id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
		double device_ms = (now() - t0) * 1000;
		say(@"mtltest: device %@ (class %s) in %.0f ms", dev ? dev.name : @"nil", dev ? object_getClassName(dev) : "-",
		    device_ms);
		if (!dev) {
			say(@"mtltest: RESULT no Metal device (see /var/tmp/sweetmtl2.log)");
			return 1;
		}
		if (qc) {
			quartzcore_check(dev);
			return 0;
		}
		NSError *err = nil;
		id<MTLLibrary> lib = [dev newLibraryWithURL:[NSURL fileURLWithPath:@LIB] error:&err];
		say(@"mtltest: library %@: %@", @LIB, lib ? @"loaded" : err);
		if (!lib) {
			say(@"mtltest: RESULT no library");
			return 1;
		}
		id<MTLCommandQueue> q = [dev newCommandQueue];
		if (strstr(getprogname(), "mrt") != NULL) {   /* air19: mtltest-airmrt runs the two-attachment tests only */
			const int failed = mrt_tests(dev, q, lib);
			if (failed < 0)
				say(@"mtltest: RESULT mrt could not run");
			else
				say(@"mtltest: RESULT mrt %d of 8 failed", failed);
			return 0;
		}
		int compute_bad = -1, render_bad = -1;
		double compute_ms = 0, render_ms = 0, repeat_ms = -1;

		/* compute */
		id<MTLFunction> kfn = [lib newFunctionWithName:@"scale_add"];
		double p0 = now();
		id<MTLComputePipelineState> cps = kfn ? [dev newComputePipelineStateWithFunction:kfn error:&err] : nil;
		say(@"mtltest: compute pipeline in %.1f ms", (now() - p0) * 1000);
		if (!cps) {
			say(@"mtltest: compute pipeline: %@", err);
		} else {
			const int N = 4096;
			id<MTLBuffer> in = [dev newBufferWithLength:N * 4 options:MTLResourceStorageModeShared];
			id<MTLBuffer> res = [dev newBufferWithLength:N * 4 options:MTLResourceStorageModeShared];
			float *p = in.contents;
			for (int i = 0; i < N; i++)
				p[i] = (float)i;
			memset(res.contents, 0, N * 4);
			id<MTLCommandBuffer> cb = [q commandBuffer];
			id<MTLComputeCommandEncoder> ce = [cb computeCommandEncoder];
			[ce setComputePipelineState:cps];
			[ce setBuffer:in offset:0 atIndex:0];
			[ce setBuffer:res offset:0 atIndex:1];
			[ce dispatchThreadgroups:MTLSizeMake(N / 64, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
			[ce endEncoding];
			if (wait_ok(cb, @"compute", &compute_ms)) {
				const float *r = res.contents;
				compute_bad = 0;
				for (int i = 0; i < N; i++)
					compute_bad += r[i] != i * 2.0f + 1.0f;
				say(@"mtltest: compute: %d of %d wrong in %.1f ms%@", compute_bad, N, compute_ms,
				    compute_bad ? [NSString stringWithFormat:@" (out[1] = %f)", r[1]] : @" (PASS)");
			}
		}

		/* render */
		MTLRenderPipelineDescriptor *rd = [MTLRenderPipelineDescriptor new];
		rd.vertexFunction = [lib newFunctionWithName:@"quad_vertex"];
		rd.fragmentFunction = [lib newFunctionWithName:@"quad_fragment"];
		rd.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm;
		p0 = now();
		id<MTLRenderPipelineState> rps = [dev newRenderPipelineStateWithDescriptor:rd error:&err];
		say(@"mtltest: render pipeline in %.1f ms", (now() - p0) * 1000);
		if (!rps) {
			say(@"mtltest: render pipeline: %@", err);
		} else {
			MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
											width:64 height:64 mipmapped:NO];
			td.usage = MTLTextureUsageRenderTarget;
			td.storageMode = MTLStorageModePrivate;
			id<MTLTexture> target = [dev newTextureWithDescriptor:td];
			id<MTLBuffer> rb = [dev newBufferWithLength:256 * 64 options:MTLResourceStorageModeShared];
			memset(rb.contents, 0x5a, 256 * 64);
			if (target && render_once(dev, q, rps, target, rb, &render_ms)) {
				const uint8_t *b = rb.contents;
				render_bad = 0;
				uint32_t first = 0;
				for (int y = 0; y < 64; y++)
					for (int x = 0; x < 64; x++) {
						const uint8_t *t = b + y * 256 + x * 4;
						BOOL inside = x < 32 && y < 32;
						uint8_t want[4] = { inside ? 255 : 0, inside ? 51 : 0, inside ? 0 : 255, 255 };
						if (memcmp(t, want, 4)) {
							if (!render_bad)
								first = (uint32_t)(t[0] | t[1] << 8 | t[2] << 16 | (uint32_t)t[3] << 24);
							render_bad++;
						}
					}
				say(@"mtltest: render: %d of 4096 texels wrong in %.1f ms%@", render_bad, render_ms,
				    render_bad ? [NSString stringWithFormat:@" (first wrong %#x)", first] : @" (PASS)");
				/* repeat: 100 frames of the same pass */
				double r0 = now();
				int done = 0;
				for (; done < 100; done++)
					if (!render_once(dev, q, rps, target, rb, NULL))
						break;
				if (done == 100) {
					repeat_ms = (now() - r0) * 1000 / 100;
					say(@"mtltest: repeat: 100 renders, %.2f ms each", repeat_ms);
				} else {
					say(@"mtltest: repeat: render %d failed", done);
				}
			} else if (!target) {
				say(@"mtltest: render: no target texture");
			}
		}
		/* air1: what a draw and a pass cost */
		double draw_us = -1, pass_us = -1;
		bench(dev, q, lib, &draw_us, &pass_us);
		g_step = "phase 4 checks";

		/* phase 4 checks, each on its own: host import, IOSurface, framebuffer fetch */
		static const uint8_t rgba_in[4] = { 255, 51, 0, 255 }, rgba_out[4] = { 0, 0, 255, 255 };
		static const uint8_t bgra_in[4] = { 0, 51, 255, 255 }, bgra_out[4] = { 255, 0, 0, 255 };
		int import_bad = -1, surface_bad = -1, fetch_bad = -1;
		uint32_t first = 0;

		/* host import: a no-copy buffer over 16 KB of our own pages, a linear texture over it, the quad drawn in place */
		if (rps) {
			void *pages = mmap(NULL, 16384, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
			memset(pages, 0x5a, 16384);
			flush_lines(pages, 16384);
			id<MTLBuffer> nb = [dev newBufferWithBytesNoCopy:pages length:16384 options:MTLResourceStorageModeShared
							    deallocator:nil];
			MTLTextureDescriptor *ld = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
											width:64 height:64 mipmapped:NO];
			ld.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
			ld.storageMode = MTLStorageModeShared;
			id<MTLTexture> lt = nb ? [nb newTextureWithDescriptor:ld offset:0 bytesPerRow:256] : nil;
			if (!nb || !lt) {
				say(@"mtltest: import: no-copy buffer %@, texture over it %@ (see sweetmtl2.log)", nb ? @"ok" : @"refused",
				    lt ? @"ok" : @"refused");
			} else if (render_once(dev, q, rps, lt, nil, NULL)) {
				flush_lines(pages, 16384);
				import_bad = wrong_texels(pages, 256, rgba_in, rgba_out, &first);
				say(@"mtltest: import: %d of 4096 texels wrong%@", import_bad,
				    import_bad ? [NSString stringWithFormat:@" (first %#x)", first] : @" (PASS)");
			}
			lt = nil;
			nb = nil;
			munmap(pages, 16384);
		}

		/* IOSurface: what CoreAnimation renders into; a BGRA surface, a texture over it, read back by locking it */
		{
			NSDictionary *props = @{
				(__bridge NSString *)kIOSurfaceWidth : @64, (__bridge NSString *)kIOSurfaceHeight : @64,
				(__bridge NSString *)kIOSurfaceBytesPerElement : @4, (__bridge NSString *)kIOSurfaceBytesPerRow : @256,
				(__bridge NSString *)kIOSurfacePixelFormat : @(0x42475241) /* 'BGRA' */
			};
			IOSurfaceRef surf = IOSurfaceCreate((__bridge CFDictionaryRef)props);
			MTLRenderPipelineDescriptor *bd = [MTLRenderPipelineDescriptor new];
			bd.vertexFunction = [lib newFunctionWithName:@"quad_vertex"];
			bd.fragmentFunction = [lib newFunctionWithName:@"quad_fragment"];
			bd.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
			id<MTLRenderPipelineState> bps = [dev newRenderPipelineStateWithDescriptor:bd error:&err];
			MTLTextureDescriptor *sd = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
											width:64 height:64 mipmapped:NO];
			sd.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
			id<MTLTexture> st = surf ? [dev newTextureWithDescriptor:sd iosurface:surf plane:0] : nil;
			if (!surf || !bps || !st) {
				say(@"mtltest: iosurface: surface %@, BGRA pipeline %@, texture %@", surf ? @"ok" : @"refused",
				    bps ? @"ok" : (id)err, st ? @"ok" : @"refused (see sweetmtl2.log)");
			} else if (render_once(dev, q, bps, st, nil, NULL)) {
				IOSurfaceLock(surf, kIOSurfaceLockReadOnly, NULL);
				size_t row = IOSurfaceGetBytesPerRow(surf);
				surface_bad = wrong_texels(IOSurfaceGetBaseAddress(surf), row, bgra_in, bgra_out, &first);
				IOSurfaceUnlock(surf, kIOSurfaceLockReadOnly, NULL);
				say(@"mtltest: iosurface: %d of 4096 texels wrong (row %zu)%@", surface_bad, row,
				    surface_bad ? [NSString stringWithFormat:@" (first %#x)", first] : @" (PASS)");
			}
			st = nil;
			if (surf)
				CFRelease(surf);
		}

		/* framebuffer fetch: the quad reads the cleared blue and writes it with red and blue swapped */
		{
			MTLRenderPipelineDescriptor *fd = [MTLRenderPipelineDescriptor new];
			fd.vertexFunction = [lib newFunctionWithName:@"quad_vertex"];
			fd.fragmentFunction = [lib newFunctionWithName:@"fetch_fragment"];
			fd.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm;
			double p0 = now();
			id<MTLRenderPipelineState> fps = [dev newRenderPipelineStateWithDescriptor:fd error:&err];
			say(@"mtltest: fetch: pipeline %@ in %.1f ms", fps ? @"made" : (id)err, (now() - p0) * 1000);
			MTLTextureDescriptor *td2 = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
											 width:64 height:64 mipmapped:NO];
			td2.usage = MTLTextureUsageRenderTarget;
			td2.storageMode = MTLStorageModePrivate;
			id<MTLTexture> ft = [dev newTextureWithDescriptor:td2];
			id<MTLBuffer> frb = [dev newBufferWithLength:256 * 64 options:MTLResourceStorageModeShared];
			if (fps && ft && render_once(dev, q, fps, ft, frb, NULL)) {
				static const uint8_t swapped[4] = { 255, 0, 0, 255 };
				fetch_bad = wrong_texels(frb.contents, 256, swapped, rgba_out, &first);
				say(@"mtltest: fetch: %d of 4096 texels wrong%@", fetch_bad,
				    fetch_bad ? [NSString stringWithFormat:@" (first %#x)", first] : @" (PASS)");
			}
		}

		say(@"mtltest: RESULT device %s, compute %s, render %s, %.2f ms per render, import %s, iosurface %s, fetch %s, "
		    @"device %.0f ms, %.1f us a draw, %.0f us a pass (pipelines: a second run of mtltest shows the cache)",
		    object_getClassName(dev), compute_bad == 0 ? "ok" : "WRONG", render_bad == 0 ? "ok" : "WRONG", repeat_ms,
		    import_bad == 0 ? "ok" : "WRONG", surface_bad == 0 ? "ok" : "WRONG", fetch_bad == 0 ? "ok" : "WRONG",
		    device_ms, draw_us, pass_us);
	}
	return 0;
}
