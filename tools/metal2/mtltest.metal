// mtltest's shaders, compiled to AIR at build time (xcrun metal + metallib, iOS 16) and loaded with newLibraryWithURL:.
#include <metal_stdlib>
using namespace metal;

kernel void scale_add(device const float *in [[buffer(0)]], device float *out [[buffer(1)]],
                      uint id [[thread_position_in_grid]])
{
	out[id] = in[id] * 2.0f + 1.0f;
}

struct Varyings {
	float4 position [[position]];
};

// The top-left quarter of the target, as two triangles; no vertex buffers.
vertex Varyings quad_vertex(uint vid [[vertex_id]])
{
	const float2 corners[6] = { float2(-1, 1), float2(0, 1), float2(-1, 0), float2(0, 1), float2(0, 0), float2(-1, 0) };
	Varyings out;
	out.position = float4(corners[vid], 0, 1);
	return out;
}

fragment float4 quad_fragment(Varyings in [[stage_in]])
{
	return float4(1.0, 0.2, 0.0, 1.0);
}

// Framebuffer fetch (programmable blending): reads what the target holds and swaps red and blue.
fragment float4 fetch_fragment(Varyings in [[stage_in]], float4 dst [[color(0)]])
{
	return dst.bgra;
}

// air1 bench (mtltest "bench" lines): a quad placed and coloured by 32 bytes set with setVertexBytes/setFragmentBytes
// before each draw, as CoreAnimation sets its per-layer constants.
struct BenchQuad {
	float2 origin;
	float2 size;
	float4 color;
};

vertex Varyings bench_vertex(uint vid [[vertex_id]], constant BenchQuad &q [[buffer(0)]])
{
	const float2 corners[6] = { float2(0, 0), float2(1, 0), float2(0, 1), float2(1, 0), float2(1, 1), float2(0, 1) };
	Varyings out;
	out.position = float4(q.origin + corners[vid] * q.size, 0, 1);
	return out;
}

fragment float4 bench_fragment(Varyings in [[stage_in]], constant BenchQuad &q [[buffer(0)]])
{
	return q.color;
}

// air19 (mtltest-airmrt): two colour attachments, as CoreAnimation's passes have them on this phone (its "A2" pipelines:
// a group or a mask drawn into attachment 1, "S1", then read back into attachment 0, "M1"). One triangle over the target.
vertex Varyings full_vertex(uint vid [[vertex_id]])
{
	const float2 p = float2((vid << 1) & 2, vid & 2);
	Varyings out;
	out.position = float4(p * 2.0 - 1.0, 0, 1);
	return out;
}

struct MrtBoth {
	float4 c0 [[color(0)]];
	float4 c1 [[color(1)]];
};

struct MrtOne {
	float4 c1 [[color(1)]];
};

// both attachments written: red into 0, green into 1
fragment MrtBoth mrt_write_both(Varyings in [[stage_in]])
{
	MrtBoth o;
	o.c0 = float4(1, 0, 0, 1);
	o.c1 = float4(0, 1, 0, 1);
	return o;
}

// attachment 1 read, written into attachment 0
fragment float4 mrt_read1(Varyings in [[stage_in]], float4 a1 [[color(1)]])
{
	return a1;
}

// the same in half precision, as CoreAnimation's _lph shaders read it
fragment half4 mrt_read1_half(Varyings in [[stage_in]], half4 a1 [[color(1)]])
{
	return a1;
}

// attachment 0 read, written into attachment 1 only
fragment MrtOne mrt_copy01(Varyings in [[stage_in]], float4 a0 [[color(0)]])
{
	MrtOne o;
	o.c1 = a0;
	return o;
}

// attachment 1 only, a constant (premultiplied half-transparent cyan)
fragment MrtOne mrt_write1(Varyings in [[stage_in]])
{
	MrtOne o;
	o.c1 = float4(0, 0.5, 0.5, 0.5);
	return o;
}

// attachment 0 times the alpha of attachment 1 (a mask in attachment 1)
fragment float4 mrt_mask(Varyings in [[stage_in]], float4 a0 [[color(0)]], float4 a1 [[color(1)]])
{
	return a0 * a1.a;
}
