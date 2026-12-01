Texture2D image : register(t0);
Texture2D depth_hud_tex : register(t1);
SamplerState def_sampler : register(s0);

cbuffer stereo3d_compose_cbuffer : register(b2) {
    int stereo_mode;
    float separation;
    float convergence;
    float hud_plane_depth;
    float guided_eps;
    float src_texel_x;
    float src_texel_y;
    float half_dst_step_x;
    float half_dst_step_y;
    int is_fp16_input;
    int rotate_steps;
    int output_sdr_tonemap;
};

#include "include/base_vs_types.hlsl"

float2 rotate_src_uv(float2 uv, int steps)
{
    float2 clamped = saturate(uv);
    if (steps == 0) {
        return clamped;
    }
    float angle = radians(90.0 * (float) steps);
    float s = 0.0;
    float c = 1.0;
    sincos(angle, s, c);
    float2x2 rot = float2x2(c, -s, s, c);
    return saturate(float2(0.5, 0.5) + mul(rot, clamped - float2(0.5, 0.5)));
}

float3 sample_src(float2 uv)
{
    return image.SampleLevel(def_sampler, rotate_src_uv(uv, rotate_steps), 0.0).rgb;
}

float3 sample_src_supersampled(float2 uv)
{
    float2 sub = (half_dst_step_x > 2.2 * src_texel_x)
        ? float2(0.25 * half_dst_step_x, 0.25 * half_dst_step_y)
        : float2(0.0, 0.0);
    if (sub.x <= 0.0) {
        return sample_src(uv);
    }
    float3 c0 = sample_src(uv + float2(-sub.x, -sub.y));
    float3 c1 = sample_src(uv + float2( sub.x, -sub.y));
    float3 c2 = sample_src(uv + float2(-sub.x,  sub.y));
    float3 c3 = sample_src(uv + float2( sub.x,  sub.y));
    return 0.25 * (c0 + c1 + c2 + c3);
}

float3 tonemap_fp16_to_sdr(float3 rgb)
{
    float3 hdr = max(rgb, float3(0.0, 0.0, 0.0));
    float3 mapped = max(hdr / (hdr + float3(1.0, 1.0, 1.0)), float3(0.0, 0.0, 0.0));
    return pow(mapped, 1.0 / 2.2);
}

float luma_for_guide(float3 rgb)
{
    float3 sdr = (is_fp16_input != 0) ? tonemap_fp16_to_sdr(rgb) : saturate(rgb);
    return dot(float3(0.299, 0.587, 0.114), sdr);
}

// 3x3 Fast Guided Filter snapping low-Hz AI depth onto high-Hz RGB edges,
// followed by static-HUD flattening toward hud_plane_depth.
float2 eval_guided_depth(float2 uv)
{
    float2 step_uv = max(
        float2(half_dst_step_x, half_dst_step_y),
        float2(src_texel_x * 2.0, src_texel_y * 2.0));
    float mean_I = 0.0;
    float mean_P = 0.0;
    float mean_II = 0.0;
    float mean_IP = 0.0;

    [unroll]
    for (int dy = -1; dy <= 1; ++dy) {
        [unroll]
        for (int dx = -1; dx <= 1; ++dx) {
            float2 suv = saturate(uv + float2((float) dx, (float) dy) * step_uv);
            float I = luma_for_guide(sample_src(suv));
            float P = depth_hud_tex.SampleLevel(def_sampler, suv, 0.0).r;
            mean_I += I;
            mean_P += P;
            mean_II += I * I;
            mean_IP += I * P;
        }
    }

    const float inv9 = 1.0 / 9.0;
    mean_I *= inv9;
    mean_P *= inv9;
    mean_II *= inv9;
    mean_IP *= inv9;

    float I_center = luma_for_guide(sample_src(uv));
    float2 dh_center = depth_hud_tex.SampleLevel(def_sampler, saturate(uv), 0.0).rg;
    float var_I = max(0.0, mean_II - mean_I * mean_I);
    float cov_IP = mean_IP - mean_I * mean_P;
    float a = cov_IP / (var_I + max(guided_eps, 1e-5));
    float b = mean_P - a * mean_I;
    float guided = saturate(a * I_center + b);
    if ((stereo_mode & 512) != 0) {
        guided = 1.0 - guided;
    }
    float d = lerp(guided, hud_plane_depth, saturate(dh_center.g));
    return float2(saturate(d), saturate(dh_center.g));
}

float4 main_ps(vertex_t input) : SV_Target
{
    int s_mode = stereo_mode & 255;
    bool s_invert = (stereo_mode & 512) != 0;
    bool s_swap = (stereo_mode & 1024) != 0;
    bool s_debug = (stereo_mode & 2048) != 0;

    if (s_mode == 1 || s_mode == 2) {
        if (input.tex_coord.x < 0.5) {
            float2 uv = float2(saturate(input.tex_coord.x * 2.0), input.tex_coord.y);
            float3 rgb = sample_src_supersampled(uv);
            rgb = (output_sdr_tonemap != 0) ? tonemap_fp16_to_sdr(rgb) : saturate(rgb);
            return float4(rgb, 1.0);
        }
        float2 uv = float2(saturate((input.tex_coord.x - 0.5) * 2.0), input.tex_coord.y);
        float2 d = eval_guided_depth(uv);
        return float4(d.xxx, 1.0);
    }

    // SBS DIBR (s_mode 3 = sbs_half, 4 = sbs_full)
    float2 uv = float2(saturate(frac(input.tex_coord.x * 2.0)), input.tex_coord.y);
    float2 center_d = eval_guided_depth(uv);
    if (s_debug) {
        return float4(center_d.xxx, 1.0);
    }

    bool is_right = input.tex_coord.x >= 0.5;
    float eye = (is_right != s_swap) ? 1.0 : -1.0;
    float d_max = center_d.x;

    [unroll]
    for (int i = -3; i <= 3; ++i) {
        float2 su = float2(saturate(uv.x + (float) i * half_dst_step_x), uv.y);
        float sd = depth_hud_tex.SampleLevel(def_sampler, su, 0.0).r;
        if (s_invert) {
            sd = 1.0 - sd;
        }
        d_max = max(d_max, sd);
    }

    float h_dist = pow(max(abs(uv.x - 0.5) * 2.0, 0.0), 1.5);
    float vignette = 1.0 - smoothstep(0.75, 1.0, h_dist);
    float shift = separation * (d_max - convergence) * vignette * (1.0 - center_d.y) * eye;
    float2 warped_uv = float2(saturate(uv.x - shift), uv.y);

    float3 rgb = sample_src_supersampled(warped_uv);
    if (output_sdr_tonemap != 0) {
        rgb = tonemap_fp16_to_sdr(rgb);
    } else if (is_fp16_input == 0) {
        rgb = saturate(rgb);
    }
    return float4(rgb, 1.0);
}
