/**
 * @file src/stereo3d_control.cpp
 * @brief Live stereoscopic 3D state hub & loopback NDJSON IPC server.
 */

#include <boost/asio.hpp>

#include "stereo3d_control.h"

#include "logging.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <deque>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <thread>
#include <unordered_map>

namespace stereo3d_control {
  namespace asio = boost::asio;
  using tcp = asio::ip::tcp;

  namespace {
    std::string lower_ascii(std::string_view s) {
      std::string out;
      out.reserve(s.size());
      for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
      }
      return out;
    }

    const char *mode_name_for_int(int mode) {
      switch (mode) {
        case 1:
          return "rgbd_half";
        case 2:
          return "rgbd_full";
        case 3:
          return "sbs_half";
        case 4:
          return "sbs_full";
        case 5:
          return "native_half";
        case 0:
        default:
          return "off";
      }
    }

    int parse_mode_value(std::string_view s) {
      const std::string low = lower_ascii(s);
      if (low == "rgbd_half" || low == "rgbd" || low == "1") {
        return 1;
      }
      if (low == "rgbd_full" || low == "2") {
        return 2;
      }
      if (low == "sbs_half" || low == "sbs" || low == "3") {
        return 3;
      }
      if (low == "sbs_full" || low == "4") {
        return 4;
      }
      if (low == "native_half" || low == "passthrough_half" || low == "5") {
        return 5;
      }
      return 0;
    }

    std::string compute_active_backend_locked(const state_t &s) {
      if (!s.stream_active) {
        return "off";
      }
      if (s.enabled && s.mode >= 1 && s.mode <= 4) {
        return "host_ai";
      }
      if (!s.hooks.empty()) {
        for (const auto &h : s.hooks) {
          const std::string lname = lower_ascii(h.name);
          const std::string lshader = lower_ascii(h.shader);
          if (lname.find("reshade") != std::string::npos || lshader.find("superdepth") != std::string::npos) {
            return "reshade";
          }
        }
        return s.hooks.front().name.empty() ? "external" : s.hooks.front().name;
      }
      if (s.enabled && (s.mode == 5 || s.output != "off")) {
        return "native";
      }
      return "off";
    }

    class bridge_server_t;

    std::mutex g_mutex;
    std::atomic<std::uint64_t> g_generation {0};
    std::uint64_t g_next_hook_id = 1;
    state_t g_state {};
    bridge_server_t *g_active_bridge = nullptr;

    std::string build_ndjson_line(const state_t &s, std::string_view type = "state") {
      nlohmann::json j = nlohmann::json::parse(state_to_json(s));
      j["type"] = type;
      return j.dump() + "\n";
    }

    class bridge_session_t: public std::enable_shared_from_this<bridge_session_t> {
    public:
      bridge_session_t(tcp::socket socket, bridge_server_t &server, std::uint64_t id):
          socket_(std::move(socket)),
          server_(server),
          id_(id) {}

      std::uint64_t id() const {
        return id_;
      }

      void start() {
        do_read();
      }

      void deliver(std::string line) {
        asio::post(socket_.get_executor(), [self = shared_from_this(), line = std::move(line)]() mutable {
          if (self->closed_) {
            return;
          }
          const bool write_in_progress = !self->write_queue_.empty();
          self->write_queue_.push_back(std::move(line));
          if (!write_in_progress) {
            self->do_write();
          }
        });
      }

      void close() {
        asio::post(socket_.get_executor(), [self = shared_from_this()]() {
          self->close_now();
        });
      }

    private:
      void close_now();

      void do_read() {
        asio::async_read_until(
          socket_,
          read_buf_,
          '\n',
          [self = shared_from_this()](const boost::system::error_code &ec, std::size_t bytes_transferred) {
            if (ec) {
              self->close_now();
              return;
            }
            std::istream is(&self->read_buf_);
            std::string line;
            std::getline(is, line);
            if (!line.empty() && line.back() == '\r') {
              line.pop_back();
            }
            if (!line.empty()) {
              self->handle_line(line);
            }
            (void) bytes_transferred;
            self->do_read();
          }
        );
      }

      void handle_line(const std::string &line);

      void do_write() {
        asio::async_write(
          socket_,
          asio::buffer(write_queue_.front()),
          [self = shared_from_this()](const boost::system::error_code &ec, std::size_t) {
            if (ec) {
              self->close_now();
              return;
            }
            self->write_queue_.pop_front();
            if (!self->write_queue_.empty()) {
              self->do_write();
            }
          }
        );
      }

      tcp::socket socket_;
      bridge_server_t &server_;
      std::uint64_t id_ = 0;
      asio::streambuf read_buf_;
      std::deque<std::string> write_queue_;
      bool closed_ = false;
    };

    class bridge_server_t {
    public:
      bridge_server_t(asio::io_context &ioc, int port):
          ioc_(ioc),
          acceptor_(ioc) {
        boost::system::error_code ec;
        tcp::endpoint ep(asio::ip::make_address("127.0.0.1"), static_cast<unsigned short>(port));
        acceptor_.open(ep.protocol(), ec);
        if (ec) {
          BOOST_LOG(warning) << "Stereo3D bridge open failed: " << ec.message();
          return;
        }
        acceptor_.set_option(asio::socket_base::reuse_address(true), ec);
        acceptor_.bind(ep, ec);
        if (ec) {
          BOOST_LOG(warning) << "Stereo3D bridge bind 127.0.0.1:" << port << " failed: " << ec.message();
          return;
        }
        acceptor_.listen(asio::socket_base::max_listen_connections, ec);
        if (ec) {
          BOOST_LOG(warning) << "Stereo3D bridge listen failed: " << ec.message();
          return;
        }
        listening_ = true;
        BOOST_LOG(info) << "Stereo3D hook bridge listening on 127.0.0.1:" << port;
        do_accept();
      }

      bool is_listening() const {
        return listening_;
      }

      void stop() {
        asio::post(ioc_, [this]() {
          boost::system::error_code ec;
          acceptor_.close(ec);
          for (auto &[id, weak_sess] : sessions_) {
            if (auto s = weak_sess.lock()) {
              s->close();
            }
          }
          sessions_.clear();
        });
      }

      void broadcast(const state_t &s) {
        if (!listening_) {
          return;
        }
        const std::string line = build_ndjson_line(s, "state");
        asio::post(ioc_, [this, line]() {
          for (auto it = sessions_.begin(); it != sessions_.end();) {
            if (auto sess = it->second.lock()) {
              sess->deliver(line);
              ++it;
            } else {
              it = sessions_.erase(it);
            }
          }
        });
      }

      void remove_session(std::uint64_t id) {
        bool changed = false;
        state_t snap;
        {
          std::lock_guard lg(g_mutex);
          auto &hooks = g_state.hooks;
          const auto old_sz = hooks.size();
          hooks.erase(
            std::remove_if(hooks.begin(), hooks.end(), [id](const hook_info_t &h) {
              return h.id == id;
            }),
            hooks.end()
          );
          if (hooks.size() != old_sz) {
            g_state.active_backend = compute_active_backend_locked(g_state);
            g_state.generation = ++g_generation;
            snap = g_state;
            changed = true;
          }
        }
        asio::post(ioc_, [this, id]() {
          sessions_.erase(id);
        });
        if (changed) {
          broadcast(snap);
        }
      }

    private:
      void do_accept() {
        acceptor_.async_accept([this](const boost::system::error_code &ec, tcp::socket socket) {
          if (!ec) {
            std::uint64_t id = 0;
            {
              std::lock_guard lg(g_mutex);
              id = g_next_hook_id++;
            }
            auto sess = std::make_shared<bridge_session_t>(std::move(socket), *this, id);
            sessions_[id] = sess;
            sess->start();
            state_t snap;
            {
              std::lock_guard lg(g_mutex);
              snap = g_state;
            }
            sess->deliver(build_ndjson_line(snap, "state"));
          }
          if (acceptor_.is_open()) {
            do_accept();
          }
        });
      }

      asio::io_context &ioc_;
      tcp::acceptor acceptor_;
      bool listening_ = false;
      std::unordered_map<std::uint64_t, std::weak_ptr<bridge_session_t>> sessions_;
    };

    void bridge_session_t::close_now() {
      if (closed_) {
        return;
      }
      closed_ = true;
      boost::system::error_code ec;
      socket_.close(ec);
      server_.remove_session(id_);
    }

    void bridge_session_t::handle_line(const std::string &line) {
      try {
        const auto j = nlohmann::json::parse(line);
        if (!j.is_object()) {
          return;
        }
        const std::string msg_type = j.value("type", "");
        if (msg_type == "ping") {
          deliver("{\"type\":\"pong\"}\n");
          return;
        }
        const bool is_hello = (msg_type == "hello") || (j.contains("hello") && j["hello"].is_string());
        if (is_hello) {
          hook_info_t hook;
          hook.id = id_;
          if (j.contains("hello") && j["hello"].is_string()) {
            hook.name = j["hello"].get<std::string>();
          } else {
            hook.name = j.value("name", "external");
          }
          hook.app = j.value("app", "");
          hook.shader = j.value("shader", "");
          hook.pid = j.value("pid", std::int64_t {0});

          state_t snap;
          {
            std::lock_guard lg(g_mutex);
            auto it = std::find_if(g_state.hooks.begin(), g_state.hooks.end(), [this](const hook_info_t &h) {
              return h.id == id_;
            });
            if (it != g_state.hooks.end()) {
              *it = hook;
            } else {
              g_state.hooks.push_back(hook);
            }
            g_state.active_backend = compute_active_backend_locked(g_state);
            g_state.generation = ++g_generation;
            snap = g_state;
          }
          BOOST_LOG(info) << "Stereo3D hook attached: " << hook.name
                          << (hook.app.empty() ? "" : " app=" + hook.app)
                          << (hook.shader.empty() ? "" : " shader=" + hook.shader);
          server_.broadcast(snap);
          return;
        }
        if (msg_type == "update" || msg_type == "set") {
          apply_patch(j.dump(), nullptr);
        }
      } catch (const std::exception &) {
        // Ignore malformed NDJSON lines from misbehaving local clients.
      }
    }

    struct bridge_guard_t: public platf::deinit_t {
      bridge_guard_t(int port):
          work_guard(asio::make_work_guard(ioc)),
          server(ioc, port) {
        {
          std::lock_guard lg(g_mutex);
          g_active_bridge = &server;
        }
        worker = std::thread([this]() {
          ioc.run();
        });
      }

      ~bridge_guard_t() override {
        {
          std::lock_guard lg(g_mutex);
          if (g_active_bridge == &server) {
            g_active_bridge = nullptr;
          }
        }
        server.stop();
        work_guard.reset();
        ioc.stop();
        if (worker.joinable()) {
          worker.join();
        }
      }

      asio::io_context ioc;
      asio::executor_work_guard<asio::io_context::executor_type> work_guard;
      bridge_server_t server;
      std::thread worker;
    };

    void broadcast_locked_copy(const state_t &snap) {
      bridge_server_t *bridge = nullptr;
      {
        std::lock_guard lg(g_mutex);
        bridge = g_active_bridge;
      }
      if (bridge != nullptr) {
        bridge->broadcast(snap);
      }
    }

    bool apply_patch_fields(const nlohmann::json &j, state_t &s) {
      bool changed = false;
      if (j.contains("enabled") && j["enabled"].is_boolean()) {
        s.enabled = j["enabled"].get<bool>();
        changed = true;
      }
      if (j.contains("mode")) {
        int next_mode = s.mode;
        if (j["mode"].is_number_integer()) {
          next_mode = std::clamp(j["mode"].get<int>(), 0, 5);
        } else if (j["mode"].is_string()) {
          next_mode = parse_mode_value(j["mode"].get<std::string>());
        }
        if (next_mode != s.mode) {
          s.mode = next_mode;
          changed = true;
        }
      }
      if (j.contains("output") && j["output"].is_string()) {
        const std::string next_out = normalize_output_name(j["output"].get<std::string>(), s.mode);
        if (next_out != s.output) {
          s.output = next_out;
          changed = true;
        }
      }
      if (j.contains("separation") && j["separation"].is_number()) {
        const float v = j["separation"].get<float>();
        if (std::isfinite(v)) {
          s.separation = std::clamp(v, 0.005f, 0.080f);
          changed = true;
        }
      }
      if (j.contains("convergence") && j["convergence"].is_number()) {
        const float v = j["convergence"].get<float>();
        if (std::isfinite(v)) {
          s.convergence = std::clamp(v, 0.0f, 1.0f);
          changed = true;
        }
      }
      if (j.contains("hud_flatten") && j["hud_flatten"].is_boolean()) {
        s.hud_flatten = j["hud_flatten"].get<bool>();
        changed = true;
      }
      if (j.contains("hud_strength") && j["hud_strength"].is_number()) {
        const float v = j["hud_strength"].get<float>();
        if (std::isfinite(v)) {
          s.hud_strength = std::clamp(v, 0.0f, 1.0f);
          changed = true;
        }
      }
      if (j.contains("depth_invert") && j["depth_invert"].is_boolean()) {
        s.depth_invert = j["depth_invert"].get<bool>();
        changed = true;
      }
      if (j.contains("depth_debug") && j["depth_debug"].is_boolean()) {
        s.depth_debug = j["depth_debug"].get<bool>();
        changed = true;
      }
      if (j.contains("eye_swap") && j["eye_swap"].is_boolean()) {
        s.eye_swap = j["eye_swap"].get<bool>();
        changed = true;
      }
      if (j.contains("depth_fps") && j["depth_fps"].is_number_integer()) {
        s.depth_fps = std::clamp(j["depth_fps"].get<int>(), 0, 120);
        changed = true;
      }
      return changed;
    }

  }  // namespace

  std::string normalize_output_name(std::string_view output, int fallback_mode) {
    const std::string low = lower_ascii(output);
    if (low == "rgbd" || low == "2d+depth" || low == "rgbd_half" || low == "rgbd_full") {
      return "rgbd";
    }
    if (low == "sbs" || low == "side_by_side" || low == "sbs_half" || low == "sbs_full") {
      return "sbs";
    }
    if (low == "tab" || low == "tb" || low == "top_bottom") {
      return "tab";
    }
    if (low == "off" || low == "2d" || low == "none") {
      return "off";
    }
    if (fallback_mode == 1 || fallback_mode == 2) {
      return "rgbd";
    }
    if (fallback_mode == 3 || fallback_mode == 4 || fallback_mode == 5) {
      return "sbs";
    }
    return "off";
  }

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
  ) {
    state_t snap;
    {
      std::lock_guard lg(g_mutex);
      g_state.stream_active = true;
      g_state.mode = std::clamp(mode, 0, 5);
      g_state.output = normalize_output_name(output, g_state.mode);
      g_state.enabled = (g_state.mode != 0 || g_state.output != "off");
      g_state.separation = std::clamp(separation, 0.005f, 0.080f);
      g_state.convergence = std::clamp(convergence, 0.0f, 1.0f);
      g_state.hud_flatten = hud_flatten;
      g_state.hud_strength = std::clamp(hud_strength, 0.0f, 1.0f);
      g_state.depth_invert = false;
      g_state.depth_debug = false;
      g_state.eye_swap = false;
      g_state.depth_fps = std::clamp(depth_fps, 0, 120);
      g_state.render_scale = std::clamp(render_scale, 1, 3);
      g_state.stream_width = std::max(0, stream_width);
      g_state.stream_height = std::max(0, stream_height);
      g_state.client_name = std::string(client_name);
      g_state.active_backend = compute_active_backend_locked(g_state);
      g_state.generation = ++g_generation;
      snap = g_state;
    }
    broadcast_locked_copy(snap);
  }

  void end_session() {
    state_t snap;
    {
      std::lock_guard lg(g_mutex);
      g_state.stream_active = false;
      g_state.enabled = false;
      g_state.mode = 0;
      g_state.output = "off";
      g_state.active_backend = "off";
      g_state.generation = ++g_generation;
      snap = g_state;
    }
    broadcast_locked_copy(snap);
  }

  std::uint64_t generation() {
    return g_generation.load(std::memory_order_acquire);
  }

  state_t snapshot() {
    std::lock_guard lg(g_mutex);
    return g_state;
  }

  state_t apply_patch(std::string_view json_body, std::string *error_out) {
    nlohmann::json j;
    try {
      j = nlohmann::json::parse(json_body);
      if (!j.is_object()) {
        if (error_out) {
          *error_out = "Expected JSON object";
        }
        return snapshot();
      }
    } catch (const std::exception &e) {
      if (error_out) {
        *error_out = e.what();
      }
      return snapshot();
    }

    state_t snap;
    bool broadcast_needed = false;
    {
      std::lock_guard lg(g_mutex);
      if (apply_patch_fields(j, g_state)) {
        g_state.active_backend = compute_active_backend_locked(g_state);
        g_state.generation = ++g_generation;
        broadcast_needed = true;
      }
      snap = g_state;
    }
    if (broadcast_needed) {
      broadcast_locked_copy(snap);
    }
    return snap;
  }

  state_t apply_query_patch(const query_patch_t &patch) {
    state_t snap;
    bool changed = false;
    {
      std::lock_guard lg(g_mutex);
      if (patch.has_enabled) {
        g_state.enabled = patch.enabled;
        changed = true;
      }
      if (patch.has_mode) {
        g_state.mode = std::clamp(patch.mode, 0, 5);
        changed = true;
      }
      if (patch.has_output) {
        g_state.output = normalize_output_name(patch.output, g_state.mode);
        changed = true;
      }
      if (patch.has_separation && std::isfinite(patch.separation)) {
        g_state.separation = std::clamp(patch.separation, 0.005f, 0.080f);
        changed = true;
      }
      if (patch.has_convergence && std::isfinite(patch.convergence)) {
        g_state.convergence = std::clamp(patch.convergence, 0.0f, 1.0f);
        changed = true;
      }
      if (patch.has_hud_flatten) {
        g_state.hud_flatten = patch.hud_flatten;
        changed = true;
      }
      if (patch.has_hud_strength && std::isfinite(patch.hud_strength)) {
        g_state.hud_strength = std::clamp(patch.hud_strength, 0.0f, 1.0f);
        changed = true;
      }
      if (patch.has_depth_invert) {
        g_state.depth_invert = patch.depth_invert;
        changed = true;
      }
      if (patch.has_depth_debug) {
        g_state.depth_debug = patch.depth_debug;
        changed = true;
      }
      if (patch.has_eye_swap) {
        g_state.eye_swap = patch.eye_swap;
        changed = true;
      }
      if (patch.has_depth_fps) {
        g_state.depth_fps = std::clamp(patch.depth_fps, 0, 120);
        changed = true;
      }
      if (changed) {
        g_state.active_backend = compute_active_backend_locked(g_state);
        g_state.generation = ++g_generation;
      }
      snap = g_state;
    }
    if (changed) {
      broadcast_locked_copy(snap);
    }
    return snap;
  }

  std::string state_to_json(const state_t &state) {
    nlohmann::json hooks_arr = nlohmann::json::array();
    for (const auto &h : state.hooks) {
      hooks_arr.push_back({
        {"id", h.id},
        {"name", h.name},
        {"app", h.app},
        {"shader", h.shader},
        {"pid", h.pid},
      });
    }
    nlohmann::json j = {
      {"status", true},
      {"generation", state.generation},
      {"stream_active", state.stream_active},
      {"enabled", state.enabled},
      {"mode", state.mode},
      {"mode_name", mode_name_for_int(state.mode)},
      {"output", state.output},
      {"separation", state.separation},
      {"convergence", state.convergence},
      {"hud_flatten", state.hud_flatten},
      {"hud_strength", state.hud_strength},
      {"depth_invert", state.depth_invert},
      {"depth_debug", state.depth_debug},
      {"eye_swap", state.eye_swap},
      {"depth_fps", state.depth_fps},
      {"render_scale", state.render_scale},
      {"stream_width", state.stream_width},
      {"stream_height", state.stream_height},
      {"client_name", state.client_name},
      {"active_backend", state.active_backend},
      {"hooks", hooks_arr},
    };
    return j.dump();
  }

  std::unique_ptr<platf::deinit_t> start_bridge(int port) {
    if (port <= 0 || port > 65535) {
      BOOST_LOG(info) << "Stereo3D hook bridge disabled (port=" << port << ')';
      return nullptr;
    }
    return std::make_unique<bridge_guard_t>(port);
  }

}  // namespace stereo3d_control
