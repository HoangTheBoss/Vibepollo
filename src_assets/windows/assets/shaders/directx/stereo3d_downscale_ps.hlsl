Texture2D image : register(t0);
SamplerState def_sampler : register(s0);

cbuffer stereo3d_downscale_cbuffer : register(b2) {
    int is_fp16;
    int3 stereo3d_downscale_pad;
};

#include "include/base_vs_types.hlsl"

float4 main_ps(vertex_t input) : SV_Target
{
    float3 rgb = image.SampleLevel(def_sampler, saturate(input.tex_coord), 0.0).rgb;
    if (is_fp16 != 0) {
        float3 hdr = max(rgb, float3(0.0, 0.0, 0.0));
        float3 mapped = max(hdr / (hdr + float3(1.0, 1.0, 1.0)), float3(0.0, 0.0, 0.0));
        rgb = pow(mapped, 1.0 / 2.2);
    } else {
        rgb = saturate(rgb);
    }
    return float4(rgb, 1.0);
}
