#pragma once

// Unified Linux desktop backend abstraction supporting:
// - GNOME Wayland (via karabiner-helper@pqrs.org GNOME Shell extension over D-Bus)
// - Hyprland Wayland (for Omarchy / Arch Linux, via Hyprland IPC sockets)
// - X11 (via EWMH / X11 tools)

#include "logger.hpp"
#include "types/application.hpp"
#include "types/focused_ui_element.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <nod/nod.hpp>
#include <optional>
#include <poll.h>
#include <pqrs/dispatcher.hpp>
#include <pqrs/osx/input_source.hpp>
#include <pqrs/osx/input_source_selector.hpp>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace krbn::linux_desktop {

struct window_info final {
  std::string wm_class;
  std::string title;
  std::string exe_path;
  pid_t pid{0};
  double x{0};
  double y{0};
  double width{0};
  double height{0};
};

inline std::string read_exe_path_for_pid(pid_t pid) {
  if (pid <= 0) {
    return "";
  }
  std::error_code ec;
  auto p = std::filesystem::read_symlink("/proc/" + std::to_string(pid) + "/exe", ec);
  return ec ? "" : p.string();
}

inline std::string run_command_stdout(const std::string& cmd) {
  std::array<char, 512> buffer{};
  std::string result;
  FILE* pipe = popen(cmd.c_str(), "r");
  if (!pipe) {
    return "";
  }
  while (fgets(buffer.data(), static_cast<int>(buffer.size()), pipe) != nullptr) {
    result += buffer.data();
  }
  pclose(pipe);
  while (!result.empty() && (result.back() == '\n' || result.back() == '\r')) {
    result.pop_back();
  }
  return result;
}

class desktop_backend {
public:
  virtual ~desktop_backend() = default;
  [[nodiscard]] virtual std::string name() const = 0;
  [[nodiscard]] virtual std::optional<window_info> get_active_window() = 0;
  virtual bool activate_window_by_pid(pid_t pid) = 0;
  virtual bool move_cursor(int x, int y) = 0;
  [[nodiscard]] virtual pqrs::osx::input_source::properties get_input_source() = 0;
  virtual bool select_input_source(const std::vector<pqrs::osx::input_source_selector::specifier>& specifiers) = 0;
};

//
// Shared input source helper (Fcitx5 -> IBus -> GNOME -> XKB)
//
class input_source_helper final {
public:
  static std::string shell_quote(const std::string& value) {
    std::string result("'");
    for (char c : value) {
      if (c == '\'') {
        result += "'\\''";
      } else {
        result += c;
      }
    }
    result += "'";
    return result;
  }

  static pqrs::osx::input_source::properties query() {
    pqrs::osx::input_source::properties props;

    // 1. Try Fcitx5 if active
    auto fcitx_im = run_command_stdout("fcitx5-remote -n 2>/dev/null");
    if (!fcitx_im.empty()) {
      props.set_input_source_id(fcitx_im);
      props.set_input_mode_id(fcitx_im);
      props.set_localized_name(fcitx_im);
      if (fcitx_im.find("pinyin") != std::string::npos || fcitx_im.find("rime") != std::string::npos) {
        props.set_first_language("zh-Hans");
        props.set_languages({"zh-Hans"});
      } else if (fcitx_im.find("mozc") != std::string::npos || fcitx_im.find("anthy") != std::string::npos) {
        props.set_first_language("ja");
        props.set_languages({"ja"});
      } else {
        props.set_first_language("en");
        props.set_languages({"en"});
      }
      return props;
    }

    // 2. Try IBus
    auto ibus_engine = run_command_stdout("ibus engine 2>/dev/null");
    if (!ibus_engine.empty() && ibus_engine.find("No engine") == std::string::npos) {
      props.set_input_source_id(ibus_engine);
      props.set_input_mode_id(ibus_engine);
      props.set_localized_name(ibus_engine);
      if (ibus_engine.find("pinyin") != std::string::npos || ibus_engine.find("libpinyin") != std::string::npos) {
        props.set_first_language("zh-Hans");
        props.set_languages({"zh-Hans"});
      } else if (ibus_engine.find("mozc") != std::string::npos || ibus_engine.find("anthy") != std::string::npos) {
        props.set_first_language("ja");
        props.set_languages({"ja"});
      } else {
        props.set_first_language("en");
        props.set_languages({"en"});
      }
      return props;
    }

    // 3. Fallback to GNOME mru-sources
    auto mru = run_command_stdout("gsettings get org.gnome.desktop.input-sources mru-sources 2>/dev/null");
    if (!mru.empty()) {
      props.set_input_source_id(mru);
      props.set_first_language("en");
      props.set_languages({"en"});
    }
    return props;
  }

  static bool select(const std::vector<pqrs::osx::input_source_selector::specifier>& specifiers) {
    if (specifiers.empty()) {
      return false;
    }
    const auto& spec = specifiers.front();
    std::string target;
    if (auto id = spec.get_input_source_id_string()) {
      target = *id;
    } else if (auto mode = spec.get_input_mode_id_string()) {
      target = *mode;
    } else if (auto lang = spec.get_language_string()) {
      target = *lang;
    }
    if (target.empty()) {
      return false;
    }

    // Strip regex anchors if present for direct engine selection
    std::string clean = target;
    if (!clean.empty() && clean.front() == '^') clean.erase(clean.begin());
    if (!clean.empty() && clean.back() == '$') clean.pop_back();

    // Try Fcitx5
    if (system(("fcitx5-remote -s " + shell_quote(clean) + " >/dev/null 2>&1").c_str()) == 0) {
      return true;
    }
    // Try IBus
    if (system(("ibus engine " + shell_quote(clean) + " >/dev/null 2>&1").c_str()) == 0) {
      return true;
    }
    return false;
  }
};

//
// GNOME Wayland backend (talks to karabiner-helper@pqrs.org via gdbus)
//
class gnome_wayland_backend final : public desktop_backend {
public:
  std::string name() const override { return "gnome-wayland"; }

  std::optional<window_info> get_active_window() override {
    auto out = run_command_stdout(
        "gdbus call --session --dest org.gnome.Shell "
        "--object-path /org/pqrs/Karabiner/GnomeHelper "
        "--method org.pqrs.Karabiner.GnomeHelper.GetActiveWindow 2>/dev/null");
    if (out.empty()) {
      return std::nullopt;
    }
    // gdbus returns: ('{"wm_class":"...","title":"...","pid":123,"x":0,"y":0,"width":800,"height":600}',)
    auto first_brace = out.find('{');
    auto last_brace = out.rfind('}');
    if (first_brace == std::string::npos || last_brace == std::string::npos || last_brace <= first_brace) {
      return std::nullopt;
    }
    try {
      auto j = nlohmann::json::parse(out.substr(first_brace, last_brace - first_brace + 1));
      window_info info;
      info.wm_class = j.value("wm_class", "");
      info.title = j.value("title", "");
      info.pid = j.value("pid", 0);
      info.exe_path = read_exe_path_for_pid(info.pid);
      info.x = j.value("x", 0.0);
      info.y = j.value("y", 0.0);
      info.width = j.value("width", 0.0);
      info.height = j.value("height", 0.0);
      if (info.wm_class.empty() && info.pid == 0) {
        return std::nullopt;
      }
      return info;
    } catch (...) {
      return std::nullopt;
    }
  }

  bool activate_window_by_pid(pid_t pid) override {
    return system(("gdbus call --session --dest org.gnome.Shell "
                   "--object-path /org/pqrs/Karabiner/GnomeHelper "
                   "--method org.pqrs.Karabiner.GnomeHelper.ActivateWindow " +
                   std::to_string(pid) + " >/dev/null 2>&1")
                      .c_str()) == 0;
  }

  bool move_cursor(int x, int y) override {
    return system(("gdbus call --session --dest org.gnome.Shell "
                   "--object-path /org/pqrs/Karabiner/GnomeHelper "
                   "--method org.pqrs.Karabiner.GnomeHelper.MovePointer " +
                   std::to_string(x) + " " + std::to_string(y) + " >/dev/null 2>&1")
                      .c_str()) == 0;
  }

  pqrs::osx::input_source::properties get_input_source() override {
    return input_source_helper::query();
  }

  bool select_input_source(const std::vector<pqrs::osx::input_source_selector::specifier>& specifiers) override {
    return input_source_helper::select(specifiers);
  }
};

//
// Hyprland Wayland backend (for Omarchy / Arch Linux)
// Uses event-driven IPC (.socket2.sock) for instant active window & layout updates,
// and command IPC (.socket.sock) for window focus, cursor positioning, and XKB switching.
//
class hyprland_backend final : public desktop_backend {
public:
  hyprland_backend() {
    start_event_listener();
  }

  ~hyprland_backend() override {
    stop_event_listener();
  }

  std::string name() const override { return "hyprland"; }

  std::optional<window_info> get_active_window() override {
    if (event_listener_active_.load()) {
      std::lock_guard<std::mutex> lock(cache_mutex_);
      if (cached_window_.has_value()) {
        return cached_window_;
      }
    }
    return query_active_window_ipc();
  }

  bool activate_window_by_pid(pid_t pid) override {
    auto resp = hypr_ipc_command("dispatch focuswindow pid:" + std::to_string(pid));
    return resp.find("ok") != std::string::npos;
  }

  bool move_cursor(int x, int y) override {
    auto resp = hypr_ipc_command("dispatch movecursor " + std::to_string(x) + " " + std::to_string(y));
    return resp.find("ok") != std::string::npos;
  }

  pqrs::osx::input_source::properties get_input_source() override {
    // Prefer Fcitx5 / IBus if active (common on Omarchy for CJK input)
    auto im = input_source_helper::query();
    if (im.get_input_source_id().has_value() && !im.get_input_source_id()->empty()) {
      return im;
    }

    // Fallback to Hyprland active keyboard layout
    std::string layout;
    {
      std::lock_guard<std::mutex> lock(cache_mutex_);
      layout = cached_layout_;
    }
    if (layout.empty()) {
      layout = query_active_layout_ipc();
    }
    if (!layout.empty()) {
      pqrs::osx::input_source::properties props;
      props.set_input_source_id(layout);
      props.set_localized_name(layout);
      props.set_first_language("en");
      props.set_languages({"en"});
      return props;
    }
    return im;
  }

  bool select_input_source(const std::vector<pqrs::osx::input_source_selector::specifier>& specifiers) override {
    if (input_source_helper::select(specifiers)) {
      return true;
    }
    // Fallback: cycle or switch Hyprland XKB layout on all keyboards
    if (!specifiers.empty()) {
      std::string target = specifiers.front().get_input_source_id_string().value_or("next");
      if (!target.empty() && target.front() == '^') target.erase(target.begin());
      if (!target.empty() && target.back() == '$') target.pop_back();
      auto resp = hypr_ipc_command("switchxkblayout all " + (target.empty() ? std::string("next") : target));
      return resp.find("ok") != std::string::npos;
    }
    return false;
  }

private:
  static std::string socket_path(const char* filename) {
    const char* sig = std::getenv("HYPRLAND_INSTANCE_SIGNATURE");
    const char* xdg = std::getenv("XDG_RUNTIME_DIR");
    if (!sig || !xdg) {
      return "";
    }
    return std::string(xdg) + "/hypr/" + sig + "/" + filename;
  }

  static std::string hypr_ipc_command(const std::string& cmd) {
    auto sock_path = socket_path(".socket.sock");
    if (sock_path.empty()) {
      return "";
    }
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
      return "";
    }
    struct sockaddr_un addr {};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, sock_path.c_str(), sizeof(addr.sun_path) - 1);
    if (connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
      close(fd);
      return "";
    }
    static_cast<void>(send(fd, cmd.data(), cmd.size(), MSG_NOSIGNAL));
    std::string resp;
    std::array<char, 2048> buf{};
    ssize_t n = 0;
    while ((n = read(fd, buf.data(), buf.size())) > 0) {
      resp.append(buf.data(), static_cast<size_t>(n));
    }
    close(fd);
    return resp;
  }

  static std::optional<window_info> query_active_window_ipc() {
    auto out = hypr_ipc_command("j/activewindow");
    if (out.empty()) {
      return std::nullopt;
    }
    try {
      auto j = nlohmann::json::parse(out);
      if (!j.is_object() || j.empty()) {
        return std::nullopt;
      }
      window_info info;
      info.wm_class = j.value("class", "");
      if (info.wm_class.empty()) {
        info.wm_class = j.value("initialClass", "");
      }
      info.title = j.value("title", "");
      info.pid = j.value("pid", 0);
      info.exe_path = read_exe_path_for_pid(info.pid);
      if (j.contains("at") && j["at"].is_array() && j["at"].size() == 2) {
        info.x = j["at"][0].get<double>();
        info.y = j["at"][1].get<double>();
      }
      if (j.contains("size") && j["size"].is_array() && j["size"].size() == 2) {
        info.width = j["size"][0].get<double>();
        info.height = j["size"][1].get<double>();
      }
      return info;
    } catch (...) {
      return std::nullopt;
    }
  }

  static std::string query_active_layout_ipc() {
    auto out = hypr_ipc_command("j/devices");
    if (out.empty()) {
      return "";
    }
    try {
      auto j = nlohmann::json::parse(out);
      if (j.contains("keyboards") && j["keyboards"].is_array()) {
        for (const auto& kb : j["keyboards"]) {
          if (kb.value("main", false) && kb.contains("active_keymap")) {
            return kb.value("active_keymap", "");
          }
        }
        if (!j["keyboards"].empty()) {
          return j["keyboards"][0].value("active_keymap", "");
        }
      }
    } catch (...) {}
    return "";
  }

  void start_event_listener() {
    auto sock2 = socket_path(".socket2.sock");
    if (sock2.empty()) {
      return;
    }
    stop_listener_.store(false);
    listener_thread_ = std::thread([this, sock2] {
      // Seed initial cache
      if (auto w = query_active_window_ipc()) {
        std::lock_guard<std::mutex> lock(cache_mutex_);
        cached_window_ = w;
      }
      if (auto l = query_active_layout_ipc(); !l.empty()) {
        std::lock_guard<std::mutex> lock(cache_mutex_);
        cached_layout_ = l;
      }

      while (!stop_listener_.load()) {
        int fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0) {
          std::this_thread::sleep_for(std::chrono::seconds(2));
          continue;
        }
        struct sockaddr_un addr {};
        addr.sun_family = AF_UNIX;
        std::strncpy(addr.sun_path, sock2.c_str(), sizeof(addr.sun_path) - 1);
        if (connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
          close(fd);
          std::this_thread::sleep_for(std::chrono::seconds(2));
          continue;
        }

        event_listener_active_.store(true);
        std::string pending;
        std::array<char, 1024> buf{};

        while (!stop_listener_.load()) {
          struct pollfd pfd {.fd = fd, .events = POLLIN, .revents = 0};
          int ret = poll(&pfd, 1, 500);
          if (ret < 0) {
            break;
          }
          if (ret == 0) {
            continue;
          }
          if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            break;
          }
          ssize_t n = read(fd, buf.data(), buf.size());
          if (n <= 0) {
            break;
          }
          pending.append(buf.data(), static_cast<size_t>(n));
          size_t nl = 0;
          while ((nl = pending.find('\n')) != std::string::npos) {
            std::string line = pending.substr(0, nl);
            pending.erase(0, nl + 1);
            if (line.starts_with("activewindow>>") || line.starts_with("activewindowv2>>")) {
              auto w = query_active_window_ipc();
              std::lock_guard<std::mutex> lock(cache_mutex_);
              cached_window_ = w;
            } else if (line.starts_with("activelayout>>")) {
              if (auto comma = line.rfind(','); comma != std::string::npos) {
                std::lock_guard<std::mutex> lock(cache_mutex_);
                cached_layout_ = line.substr(comma + 1);
              }
            }
          }
        }

        event_listener_active_.store(false);
        close(fd);
      }
    });
  }

  void stop_event_listener() {
    stop_listener_.store(true);
    if (listener_thread_.joinable()) {
      listener_thread_.join();
    }
  }

  std::mutex cache_mutex_;
  std::optional<window_info> cached_window_;
  std::string cached_layout_;
  std::atomic<bool> stop_listener_{false};
  std::atomic<bool> event_listener_active_{false};
  std::thread listener_thread_;
};

//
// X11 backend (EWMH via xprop/xdotool fallback)
//
class x11_backend final : public desktop_backend {
public:
  std::string name() const override { return "x11"; }

  std::optional<window_info> get_active_window() override {
    auto win_id = run_command_stdout("xprop -root _NET_ACTIVE_WINDOW 2>/dev/null | awk '{print $NF}'");
    if (win_id.empty() || win_id == "0x0" || win_id.find("0x") != 0) {
      return std::nullopt;
    }

    window_info info;
    auto cls = run_command_stdout("xprop -id " + win_id + " WM_CLASS 2>/dev/null");
    if (auto last_q = cls.rfind('"'); last_q != std::string::npos && last_q > 0) {
      if (auto prev_q = cls.rfind('"', last_q - 1); prev_q != std::string::npos) {
        info.wm_class = cls.substr(prev_q + 1, last_q - prev_q - 1);
      }
    }

    auto pid_str = run_command_stdout("xprop -id " + win_id + " _NET_WM_PID 2>/dev/null | awk '{print $NF}'");
    if (!pid_str.empty()) {
      try {
        info.pid = static_cast<pid_t>(std::stol(pid_str));
        info.exe_path = read_exe_path_for_pid(info.pid);
      } catch (...) {}
    }

    if (info.wm_class.empty() && info.pid == 0) {
      return std::nullopt;
    }
    return info;
  }

  bool activate_window_by_pid(pid_t pid) override {
    return system(("xdotool search --pid " + std::to_string(pid) + " windowactivate >/dev/null 2>&1").c_str()) == 0;
  }

  bool move_cursor(int x, int y) override {
    return system(("xdotool mousemove " + std::to_string(x) + " " + std::to_string(y) + " >/dev/null 2>&1").c_str()) == 0;
  }

  pqrs::osx::input_source::properties get_input_source() override {
    return input_source_helper::query();
  }

  bool select_input_source(const std::vector<pqrs::osx::input_source_selector::specifier>& specifiers) override {
    return input_source_helper::select(specifiers);
  }
};

inline std::unique_ptr<desktop_backend> create_desktop_backend() {
  if (const char* hypr = std::getenv("HYPRLAND_INSTANCE_SIGNATURE"); hypr && hypr[0] != '\0') {
    return std::make_unique<hyprland_backend>();
  }
  const char* session_type = std::getenv("XDG_SESSION_TYPE");
  const char* desktop = std::getenv("XDG_CURRENT_DESKTOP");
  std::string st = session_type ? session_type : "";
  std::string de = desktop ? desktop : "";
  if (st == "wayland" && de.find("GNOME") != std::string::npos) {
    return std::make_unique<gnome_wayland_backend>();
  }
  return std::make_unique<x11_backend>();
}

} // namespace krbn::linux_desktop
