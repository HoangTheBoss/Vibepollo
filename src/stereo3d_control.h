/**
 * @file src/stereo3d_control.h
 * @brief Live stereoscopic 3D state hub & localhost bridge for host AI and external shader hooks (e.g. ReShade SuperDepth3D).
 */
#pragma once

#include "platform/common.h"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace stereo3d_control {

  struct hook_info_t {
    std::uint64_t id = 0;
    std::string name;
    std::string app;
    std::string shader;
    std::int64_t pid = 0;
  };

  struct state_t {
    std::uint64_t generation = 0;
    bool stream_active = false;
    int mode = 0;  // 0=off, 1=rgbd_half, 2=rgbd_full, 3=sbs_half, 4=sbs_full, 5=native_half
    std::string output = "off";  // "off", "sbs", "rgbd", "tab"
    bool enabled = false;
    float separation = 0.035f;
    float convergence = 0.50f;
    bool hud_flatten = true;
    float hud_strength = 0.85f;
    bool depth_invert = false;
    bool depth_debug = false;
    bool eye_swap = false;
    int depth_fps = 30;
    int render_scale = 2;
    int stream_width = 0;
    int stream_height = 0;
    std::string client_name;
    std::vector<hook_info_t> hooks;
    std::string active_backend = "off";
  };

  std::string normalize_output_name(std::string_view output, int fallback_mode = 0);

  void begin_session(
    int mode,
    std::string_view output,
    float separation,
    float convergence,
    bool hud_flatten,
    float hud_strength,
    int depth_fps,
    int render_scale,
    int stream_width,
    int stream_height,
    std::string_view client_name
  );

  void end_session();

  std::uint64_t generation();

  state_t snapshot();

  state_t apply_patch(
    std::string_view json_body,
    std::string *error_out = nullptr
  );

  struct query_patch_t {
    bool has_enabled = false;
    bool enabled = false;
    bool has_mode = false;
    int mode = 0;
    bool has_output = false;
    std::string output;
    bool has_separation = false;
    float separation = 0.035f;
    bool has_convergence = false;
    float convergence = 0.50f;
    bool has_hud_flatten = false;
    bool hud_flatten = true;
    bool has_hud_strength = false;
    float hud_strength = 0.85f;
    bool has_depth_invert = false;
    bool depth_invert = false;
    bool has_depth_debug = false;
    bool depth_debug = false;
    bool has_eye_swap = false;
    bool eye_swap = false;
    bool has_depth_fps = false;
    int depth_fps = 30;
  };

  state_t apply_query_patch(const query_patch_t &patch);

  std::string state_to_json(const state_t &state);

  std::unique_ptr<platf::deinit_t> start_bridge(int port);

}  // namespace stereo3d_control
