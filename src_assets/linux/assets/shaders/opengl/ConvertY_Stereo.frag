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

// 1 = rgbd_half, 2 = rgbd_full, 3 = sbs_half, 4 = sbs_full
uniform int stereo_mode;
// x = separation, y = convergence, z = hud_plane_depth, w = guided_eps
uniform vec4 stereo_params;
uniform vec2 src_texel;
uniform vec2 half_dst_step;

in vec2 tex;
layout(location = 0) out float color;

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

vec3 sample_rgb_supersampled(vec2 uv) {
  vec2 sub = (half_dst_step.x > 2.2 * src_texel.x) ? (0.25 * half_dst_step) : vec2(0.0);
  if (sub.x <= 0.0) {
    return texture(image, clamp(uv, 0.0, 1.0)).rgb;
  }
  vec3 c0 = texture(image, clamp(uv + vec2(-sub.x, -sub.y), 0.0, 1.0)).rgb;
  vec3 c1 = texture(image, clamp(uv + vec2( sub.x, -sub.y), 0.0, 1.0)).rgb;
  vec3 c2 = texture(image, clamp(uv + vec2(-sub.x,  sub.y), 0.0, 1.0)).rgb;
  vec3 c3 = texture(image, clamp(uv + vec2( sub.x,  sub.y), 0.0, 1.0)).rgb;
  return 0.25 * (c0 + c1 + c2 + c3);
}

float luma_bt601(vec3 rgb) {
  return dot(vec3(0.299, 0.587, 0.114), rgb);
}

// 3x3 Fast Guided Filter snapping low-Hz AI depth onto 60 Hz RGB edges,
// followed by static-HUD flattening to stereo_params.z.
vec2 eval_guided_depth(vec2 uv) {
  vec2 step_uv = max(half_dst_step, src_texel * 2.0);
  float mean_I = 0.0;
  float mean_P = 0.0;
  float mean_II = 0.0;
  float mean_IP = 0.0;

  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      vec2 suv = clamp(uv + vec2(float(dx), float(dy)) * step_uv, 0.0, 1.0);
      float I = luma_bt601(texture(image, suv).rgb);
      float P = texture(depth_hud_tex, suv).r;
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

  float I_center = luma_bt601(texture(image, clamp(uv, 0.0, 1.0)).rgb);
  vec2 dh_center = texture(depth_hud_tex, clamp(uv, 0.0, 1.0)).rg;
  float var_I = max(0.0, mean_II - mean_I * mean_I);
  float cov_IP = mean_IP - mean_I * mean_P;
  float a = cov_IP / (var_I + max(stereo_params.w, 1e-5));
  float b = mean_P - a * mean_I;
  float guided = clamp(a * I_center + b, 0.0, 1.0);
  if ((stereo_mode & 512) != 0) {
    guided = 1.0 - guided;
  }
  float d = mix(guided, stereo_params.z, clamp(dh_center.g, 0.0, 1.0));
  return vec2(clamp(d, 0.0, 1.0), clamp(dh_center.g, 0.0, 1.0));
}

void main() {
  int s_mode = stereo_mode & 255;
  bool s_invert = (stereo_mode & 512) != 0;
  bool s_swap = (stereo_mode & 1024) != 0;
  bool s_debug = (stereo_mode & 2048) != 0;

  if (s_mode == 1 || s_mode == 2) {
    if (tex.x < 0.5) {
      vec2 uv = vec2(clamp(tex.x * 2.0, 0.0, 1.0), tex.y);
      vec3 rgb = apply_lut(sample_rgb_supersampled(uv));
      float y = dot(color_vec_y.xyz, rgb) + color_vec_y.w;
      color = y * range_y.x + range_y.y;
    } else {
      vec2 uv = vec2(clamp((tex.x - 0.5) * 2.0, 0.0, 1.0), tex.y);
      vec2 d = eval_guided_depth(uv);
      float y = dot(color_vec_y.xyz, vec3(d.x)) + color_vec_y.w;
      color = y * range_y.x + range_y.y;
    }
    return;
  }

  // SBS DIBR (stereo_mode 3 = sbs_half, 4 = sbs_full)
  vec2 uv = vec2(clamp(fract(tex.x * 2.0), 0.0, 1.0), tex.y);
  vec2 center_d = eval_guided_depth(uv);
  if (s_debug) {
    float y = dot(color_vec_y.xyz, vec3(center_d.x)) + color_vec_y.w;
    color = y * range_y.x + range_y.y;
    return;
  }
  bool is_right = tex.x >= 0.5;
  float eye = (is_right != s_swap) ? 1.0 : -1.0;
  float d_max = center_d.x;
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
  float shift = stereo_params.x * (d_max - stereo_params.y) * vignette * (1.0 - center_d.y) * eye;
  vec2 warped_uv = vec2(clamp(uv.x - shift, 0.0, 1.0), uv.y);

  vec3 rgb = apply_lut(sample_rgb_supersampled(warped_uv));
  float y = dot(color_vec_y.xyz, rgb) + color_vec_y.w;
  color = y * range_y.x + range_y.y;
}
