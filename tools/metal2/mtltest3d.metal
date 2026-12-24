// mtltest3d's shaders: what 3D programs ask of Metal, in small pieces with known results, and one scene (mtltest3d.m).
#include <metal_stdlib>
using namespace metal;

// ---- the small pieces ----

struct Flat {
	float4 rect;     // x0, y0, x1, y1 in clip space
	float4 color;
	float z;
	float pad[3];
};

struct Plain {
	float4 position [[position]];
	float4 color;
	float2 uv;
};

static float2 corner(uint vid)
{
	const float2 c[6] = { float2(0, 0), float2(1, 0), float2(0, 1), float2(1, 0), float2(1, 1), float2(0, 1) };
	return c[vid];
}

vertex Plain flat_vertex(uint vid [[vertex_id]], constant Flat &f [[buffer(0)]])
{
	const float2 c = corner(vid);
	Plain out;
	out.position = float4(mix(f.rect.xy, f.rect.zw, c), f.z, 1);
	out.color = f.color;
	out.uv = float2(c.x, 1 - c.y);
	return out;
}

fragment float4 flat_fragment(Plain in [[stage_in]])
{
	return in.color;
}

// a vertex descriptor's attributes: float3, half2, uchar4 normalized
struct Fetched {
	float3 position [[attribute(0)]];
	float2 uv [[attribute(1)]];
	float4 color [[attribute(2)]];
};

vertex Plain fetch_vertex(Fetched in [[stage_in]])
{
	Plain out;
	out.position = float4(in.position, 1);
	out.color = in.color;
	out.uv = in.uv;
	return out;
}

fragment float4 fetched_fragment(Plain in [[stage_in]])
{
	return float4(in.uv.x > 0.4 && in.uv.x < 0.6 ? in.color.rgb : float3(0), 1);
}

// level 0 to 3 of a mipmapped texture, one in each quarter of the target
fragment float4 level_fragment(Plain in [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]])
{
	const float l = (in.uv.x < 0.5 ? 0 : 1) + (in.uv.y < 0.5 ? 0 : 2);
	return t.sample(s, float2(0.5), level(l));
}

fragment float4 last_level_fragment(Plain in [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]])
{
	return float4(t.sample(s, in.uv, level(16)).rgb, 1);
}

fragment float4 texture_fragment(Plain in [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]])
{
	return t.sample(s, in.uv);
}

fragment float4 cube_fragment(Plain in [[stage_in]], texturecube<float> t [[texture(0)]], sampler s [[sampler(0)]])
{
	const float3 to[6] = { float3(1, 0, 0), float3(-1, 0, 0), float3(0, 1, 0), float3(0, -1, 0), float3(0, 0, 1), float3(0, 0, -1) };
	return t.sample(s, to[min(int(in.uv.x * 6), 5)]);
}

fragment float4 layers_fragment(Plain in [[stage_in]], texture2d_array<float> a [[texture(0)]], texture3d<float> v [[texture(1)]],
                                sampler s [[sampler(0)]])
{
	const uint n = min(uint(in.uv.x * 4), 3u);
	return in.uv.y < 0.5 ? a.sample(s, float2(0.5), n) : v.sample(s, float3(0.5, 0.5, (n + 0.5) / 4));
}

fragment float4 compare_fragment(Plain in [[stage_in]], depth2d<float> d [[texture(0)]], sampler s [[sampler(0)]])
{
	return float4(float3(d.sample_compare(s, in.uv, 0.5)), 1);
}

fragment float4 half_fragment(Plain in [[stage_in]], texture2d<float> t [[texture(0)]])
{
	return float4(t.read(uint2(in.position.xy)).rgb * 0.25, 1);
}

// 4096 instances, each its own pixel of 64 x 64
vertex Plain instance_vertex(uint vid [[vertex_id]], uint iid [[instance_id]])
{
	const float2 at = float2(iid % 64, iid / 64) + corner(vid);
	Plain out;
	out.position = float4(at.x / 32 - 1, 1 - at.y / 32, 0.5, 1);
	out.color = float4((iid % 64) / 255.0, (iid / 64) / 255.0, 1, 1);
	out.uv = float2(0);
	return out;
}

struct Made {
	packed_float4 position;
	packed_float4 color;
};

kernel void make_vertices(device Made *out [[buffer(0)]], uint id [[thread_position_in_grid]])
{
	const uint q = id / 6;
	const float2 at = (float2(q % 8, q / 8) + corner(id % 6)) / 4 - 1;
	out[id].position = float4(at, 0.5, 1);
	out[id].color = float4((q % 8) / 7.0, (q / 8) / 7.0, 0, 1);
}

vertex Plain made_vertex(uint vid [[vertex_id]], device const Made *in [[buffer(0)]])
{
	Plain out;
	out.position = float4(in[vid].position);
	out.color = float4(in[vid].color);
	out.uv = float2(0);
	return out;
}

struct Arguments {
	texture2d<float> t [[id(0)]];
	sampler s [[id(1)]];
	constant float4 *tint [[id(2)]];
};

fragment float4 argument_fragment(Plain in [[stage_in]], constant Arguments &a [[buffer(0)]])
{
	return a.t.sample(a.s, in.uv) * a.tint[0];
}

// ---- the scene ----

struct Scene {
	float4x4 view;          // the world to the clip space
	float4x4 light;         // the world to the shadow map's
	float4 sun;             // towards it
	float4 eye;
	float time;
	float pad[3];
};

struct Thing {
	float4x4 model;
	float4 tint;
};

struct Solid {
	float3 position [[attribute(0)]];
	float3 normal [[attribute(1)]];
	float2 uv [[attribute(2)]];
};

struct Lit {
	float4 position [[position]];
	float3 world;
	float3 normal;
	float2 uv;
	float3 shade;           // in the shadow map
	float3 tint;
};

vertex Lit thing_vertex(Solid in [[stage_in]], constant Scene &s [[buffer(1)]], constant Thing &t [[buffer(2)]])
{
	const float4 w = t.model * float4(in.position, 1);
	const float4 l = s.light * w;
	Lit out;
	out.position = s.view * w;
	out.world = w.xyz;
	out.normal = (t.model * float4(in.normal, 0)).xyz;
	out.uv = in.uv;
	out.shade = float3(l.x * 0.5 + 0.5, 0.5 - l.y * 0.5, l.z);
	out.tint = t.tint.rgb;
	return out;
}

vertex float4 shadow_vertex(Solid in [[stage_in]], constant Scene &s [[buffer(1)]], constant Thing &t [[buffer(2)]])
{
	return s.light * (t.model * float4(in.position, 1));
}

static float height(float2 p)
{
	return 0.6 * sin(p.x * 0.35) * cos(p.y * 0.3) + 0.15 * sin(p.x * 1.7 + p.y * 1.3);
}

// a ground of 128 x 128 squares without vertex buffers
vertex Lit ground_vertex(uint vid [[vertex_id]], constant Scene &s [[buffer(1)]])
{
	const uint q = vid / 6;
	const float2 at = (float2(q % 128, q / 128) + corner(vid % 6)) * 0.5 - 32;
	const float h = height(at), dx = height(at + float2(0.1, 0)) - h, dz = height(at + float2(0, 0.1)) - h;
	const float4 w = float4(at.x, h - 1, at.y, 1);
	const float4 l = s.light * w;
	Lit out;
	out.position = s.view * w;
	out.world = w.xyz;
	out.normal = normalize(float3(-dx, 0.1, -dz));
	out.uv = at * 0.5;
	out.shade = float3(l.x * 0.5 + 0.5, 0.5 - l.y * 0.5, l.z);
	out.tint = float3(0.45, 0.7, 0.4);
	return out;
}

fragment float4 lit_fragment(Lit in [[stage_in]], constant Scene &s [[buffer(1)]], texture2d<float> picture [[texture(0)]],
                             depth2d<float> shadows [[texture(1)]], sampler soft [[sampler(0)]], sampler compare [[sampler(1)]])
{
	const float3 n = normalize(in.normal), to = normalize(s.eye.xyz - in.world), h = normalize(to + s.sun.xyz);
	float sun = 0;
	for (int y = 0; y < 2; y++)
		for (int x = 0; x < 2; x++)
			sun += shadows.sample_compare(compare, in.shade.xy + (float2(x, y) - 0.5) / 1024, in.shade.z - 0.003);
	sun *= 0.25 * saturate(dot(n, s.sun.xyz));
	float3 c = picture.sample(soft, in.uv).rgb * in.tint;
	c = c * (0.25 + 0.85 * sun) + 0.4 * sun * pow(saturate(dot(n, h)), 24.0);
	const float fog = saturate((length(s.eye.xyz - in.world) - 14) / 26);
	return float4(mix(c, float3(0.55, 0.7, 0.9), fog), 1);
}

vertex Plain sky_vertex(uint vid [[vertex_id]])
{
	const float2 c = corner(vid);
	Plain out;
	out.position = float4(c * 2 - 1, 1, 1);
	out.color = mix(float4(0.55, 0.7, 0.9, 1), float4(0.15, 0.35, 0.75, 1), c.y);
	out.uv = c;
	return out;
}

// sparks: instanced, turned to the eye, added to what is there
vertex Plain spark_vertex(uint vid [[vertex_id]], uint iid [[instance_id]], constant Scene &s [[buffer(1)]])
{
	const float a = iid * 2.399963, r = 2 + 0.006 * iid, up = fract(iid * 0.618 + s.time * 0.15) * 6;
	const float2 c = corner(vid) * 2 - 1;
	Plain out;
	out.position = s.view * float4(cos(a + s.time * 0.2) * r, up - 0.5, sin(a + s.time * 0.2) * r, 1);
	out.position.xy += c * float2(0.05, 0.05 * 750 / 1670);
	out.color = float4(1.0, 0.6, 0.2, 1) * (1 - up / 6) * 0.6;
	out.uv = c;
	return out;
}

fragment float4 spark_fragment(Plain in [[stage_in]])
{
	return in.color * saturate(1 - dot(in.uv, in.uv));
}
