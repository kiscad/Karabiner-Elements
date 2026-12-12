// Linux Karabiner-MultitouchExtension:
// Monitors multitouch touchpads via libevdev (ABS_MT_*) and publishes
// multitouch_extension_finger_count_* variables to karabiner-core-service daemon.

#include "constants.hpp"
#include "core_service_daemon_client.hpp"
#include "dispatcher_utility.hpp"
#include "filesystem_utility.hpp"
#include "karabiner_version.h"
#include "logger.hpp"
#include <atomic>
#include <chrono>
#include <csignal>
#include <fcntl.h>
#include <filesystem>
#include <libevdev/libevdev.h>
#include <linux/input.h>
#include <nlohmann/json.hpp>
#include <poll.h>
#include <string>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <vector>

namespace {

std::atomic<bool> g_terminate{false};

void signal_handler(int) {
  g_terminate.store(true);
}

struct touch_slot final {
  int32_t tracking_id{-1};
  double norm_x{0.5};
  double norm_y{0.5};
};

std::string find_touchpad_devnode() {
  std::error_code ec;
  for (const auto& entry : std::filesystem::directory_iterator("/dev/input", ec)) {
    auto name = entry.path().filename().string();
    if (!name.starts_with("event")) {
      continue;
    }
    int fd = open(entry.path().c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
      continue;
    }
    struct libevdev* dev = nullptr;
    bool is_mt_touchpad = false;
    if (libevdev_new_from_fd(fd, &dev) == 0) {
      if (libevdev_has_event_code(dev, EV_ABS, ABS_MT_POSITION_X) &&
          libevdev_has_event_code(dev, EV_ABS, ABS_MT_POSITION_Y) &&
          libevdev_has_event_code(dev, EV_ABS, ABS_MT_TRACKING_ID) &&
          libevdev_has_event_code(dev, EV_KEY, BTN_TOOL_FINGER)) {
        is_mt_touchpad = true;
      }
      libevdev_free(dev);
    }
    close(fd);
    if (is_mt_touchpad) {
      return entry.path().string();
    }
  }
  return "";
}

} // namespace

int main() {
  signal(SIGINT, signal_handler);
  signal(SIGTERM, signal_handler);
  signal(SIGPIPE, SIG_IGN);

  auto scoped_dispatcher_manager = krbn::dispatcher_utility::initialize_dispatchers();

  if (!krbn::constants::get_user_log_directory().empty()) {
    krbn::logger::set_async_rotating_logger(
        "multitouch_extension",
        krbn::constants::get_user_log_directory() / "multitouch_extension.log",
        krbn::filesystem_utility::permissions_0700);
  }

  krbn::logger::get_logger()->info("karabiner-multitouch-extension version {0} starting...", karabiner_version);

  krbn::core_service_daemon_client client;
  std::atomic<bool> connected{false};
  client.connected.connect([&] { connected.store(true); });
  client.closed.connect([&] { connected.store(false); });
  client.async_start();

  while (!g_terminate.load()) {
    auto devnode = find_touchpad_devnode();
    if (devnode.empty()) {
      std::this_thread::sleep_for(std::chrono::seconds(2));
      continue;
    }

    int fd = open(devnode.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
      std::this_thread::sleep_for(std::chrono::seconds(2));
      continue;
    }

    struct libevdev* dev = nullptr;
    if (libevdev_new_from_fd(fd, &dev) != 0) {
      close(fd);
      std::this_thread::sleep_for(std::chrono::seconds(2));
      continue;
    }

    const auto* abs_x = libevdev_get_abs_info(dev, ABS_MT_POSITION_X);
    const auto* abs_y = libevdev_get_abs_info(dev, ABS_MT_POSITION_Y);
    double min_x = abs_x ? abs_x->minimum : 0;
    double max_x = (abs_x && abs_x->maximum > abs_x->minimum) ? abs_x->maximum : 1;
    double min_y = abs_y ? abs_y->minimum : 0;
    double max_y = (abs_y && abs_y->maximum > abs_y->minimum) ? abs_y->maximum : 1;

    std::unordered_map<int32_t, touch_slot> slots;
    int32_t current_slot = 0;
    nlohmann::json last_vars;

    while (!g_terminate.load()) {
      struct pollfd pfd {.fd = fd, .events = POLLIN, .revents = 0};
      int ret = poll(&pfd, 1, 500);
      if (ret > 0 && (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))) {
        break;
      }
      if (ret > 0 && (pfd.revents & POLLIN)) {
        struct input_event ev {};
        int rc = 0;
        while ((rc = libevdev_next_event(dev, LIBEVDEV_READ_FLAG_NORMAL, &ev)) == LIBEVDEV_READ_STATUS_SUCCESS ||
               rc == LIBEVDEV_READ_STATUS_SYNC) {
          if (ev.type == EV_ABS) {
            if (ev.code == ABS_MT_SLOT) {
              current_slot = ev.value;
            } else if (ev.code == ABS_MT_TRACKING_ID) {
              slots[current_slot].tracking_id = ev.value;
            } else if (ev.code == ABS_MT_POSITION_X) {
              slots[current_slot].norm_x = (ev.value - min_x) / (max_x - min_x);
            } else if (ev.code == ABS_MT_POSITION_Y) {
              slots[current_slot].norm_y = (ev.value - min_y) / (max_y - min_y);
            }
          } else if (ev.type == EV_SYN && ev.code == SYN_REPORT) {
            int total = 0, upper = 0, lower = 0, left = 0, right = 0;
            for (const auto& [slot_id, s] : slots) {
              if (s.tracking_id < 0) continue;
              ++total;
              if (s.norm_y < 0.5) ++upper; else ++lower;
              if (s.norm_x < 0.5) ++left; else ++right;
            }
            nlohmann::json vars{
                {"multitouch_extension_finger_count_total", total},
                {"multitouch_extension_finger_count_upper_half_area", upper},
                {"multitouch_extension_finger_count_lower_half_area", lower},
                {"multitouch_extension_finger_count_left_half_area", left},
                {"multitouch_extension_finger_count_right_half_area", right},
            };
            if (connected.load() && vars != last_vars) {
              last_vars = vars;
              client.async_set_variables(vars);
            }
          }
        }
      }
    }

    libevdev_free(dev);
    close(fd);
  }

  client.async_stop();
  return 0;
}
