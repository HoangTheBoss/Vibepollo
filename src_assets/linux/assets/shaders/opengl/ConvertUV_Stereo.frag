#version 300 es

#ifdef GL_ES
precision highp float;
#endif

uniform sampler2D image;
uniform sampler2D output_lut;
uniform sampler2D depth_hud_tex;

layout(shared) uniform ColorMatrix {
  vec4 color_vec_y;
  vec4 color_vec_u;
  vec4 color_vec_v;
  vec2 range_y;
  vec2 range_uv;
};

uniform int stereo_mode;
uniform vec4 stereo_params;
uniform vec2 src_texel;
uniform vec2 half_dst_step;

in vec2 tex;
layout(location = 0) out vec2 color;

float output_lut_coordinate(float value) {
  float size = float(textureSize(output_lut, 0).x);
  return (clamp(value, 0.0, 1.0) * (size - 1.0) + 0.5) / size;
}

vec3 apply_lut(vec3 rgb) {
  return vec3(
    texture(output_lut, vec2(output_lut_coordinate(rgb.r), 0.5)).r,
    texture(output_lut, vec2(output_lut_coordinate(rgb.g), 0.5)).g,
    texture(output_lut, vec2(output_lut_coordinate(rgb.b), 0.5)).b
  );
}

vec2 sbs_warp_uv(vec2 uv, float eye, bool s_invert) {
  vec2 dh = texture(depth_hud_tex, clamp(uv, 0.0, 1.0)).rg;
  float d_max = s_invert ? (1.0 - dh.r) : dh.r;
  for (int i = -3; i <= 3; ++i) {
    vec2 su = vec2(clamp(uv.x + float(i) * half_dst_step.x, 0.0, 1.0), uv.y);
    float sd = texture(depth_hud_tex, su).r;
    if (s_invert) {
      sd = 1.0 - sd;
    }
    d_max = max(d_max, sd);
  }
  float h_dist = pow(abs(uv.x - 0.5) * 2.0, 1.5);
  float vignette = 1.0 - smoothstep(0.75, 1.0, h_dist);
  float shift = stereo_params.x * (d_max - stereo_params.y) * vignette * (1.0 - dh.g) * eye;
  return vec2(clamp(uv.x - shift, 0.0, 1.0), uv.y);
}

void main() {
  int s_mode = stereo_mode & 255;
  bool s_invert = (stereo_mode & 512) != 0;
  bool s_swap = (stereo_mode & 1024) != 0;
  bool s_debug = (stereo_mode & 2048) != 0;

  // Neutral chroma on grayscale depth half so sharp depth edges never suffer color bleed.
  if (((s_mode == 1 || s_mode == 2) && tex.x >= 0.5) || ((s_mode == 3 || s_mode == 4) && s_debug)) {
    color = vec2(color_vec_u.w, color_vec_v.w) * range_uv.x + range_uv.y;
    return;
  }

  vec2 eye_uv = vec2(clamp(fract(tex.x * 2.0), 0.0, 1.0), tex.y);
  // Compute horizontally subsampled UV inside [0, 1] so samples never cross the center seam.
  vec2 uv0 = vec2(max(0.0, eye_uv.x - 0.5 * half_dst_step.x), eye_uv.y);
  vec2 uv1 = vec2(min(1.0, eye_uv.x + 0.5 * half_dst_step.x), eye_uv.y);

  if (s_mode == 3 || s_mode == 4) {
    bool is_right = tex.x >= 0.5;
    float eye = (is_right != s_swap) ? 1.0 : -1.0;
    uv0 = sbs_warp_uv(uv0, eye, s_invert);
    uv1 = sbs_warp_uv(uv1, eye, s_invert);
  }

  vec3 rgb_l = apply_lut(texture(image, uv0).rgb);
  vec3 rgb_r = apply_lut(texture(image, uv1).rgb);
  vec3 rgb = 0.5 * (rgb_l + rgb_r);

  float cb = dot(color_vec_u.xyz, rgb) + color_vec_u.w;
  float cr = dot(color_vec_v.xyz, rgb) + color_vec_v.w;
  color = vec2(cb, cr) * range_uv.x + range_uv.y;
}
