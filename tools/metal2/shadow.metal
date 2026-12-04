// metal10 (2026-12-04): the panel-sized "shadow" of a frame the display shows (kernel patch 0156), drawn by the GPU.
// One triangle over the whole target; the frame is sampled with a linear filter (828x1792 -> 720x1604).
#include <metal_stdlib>
using namespace metal;

struct SweetShadowVertex {
    float4 position [[position]];
    float2 uv;
};

vertex SweetShadowVertex sweet_shadow_vertex(uint vid [[vertex_id]])
{
    float2 p = float2((vid << 1) & 2, vid & 2);     // (0,0) (2,0) (0,2)
    SweetShadowVertex out;
    out.position = float4(p * 2.0 - 1.0, 0.0, 1.0);
    out.uv = float2(p.x, 1.0 - p.y);                // texture rows top-down
    return out;
}

fragment half4 sweet_shadow_fragment(SweetShadowVertex in [[stage_in]], texture2d<half> frame [[texture(0)]],
                                     sampler linear [[sampler(0)]])
{
    return frame.sample(linear, in.uv);
}
