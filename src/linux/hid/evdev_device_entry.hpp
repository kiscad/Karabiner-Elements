#pragma once

// Per-device Linux evdev reader, safe EVIOCGRAB manager, Caps Lock LED writer,
// and optional Logitech HID++ 2.0 /dev/hidraw session bridge.

#include "connected_device.hpp"
#include "core_configuration/core_configuration.hpp"
#include "evdev_hid_mapping.hpp"
#include "event_queue.hpp"
#include "hid_report_only_events/logitech/hidpp/session.hpp"
#include "logger.hpp"
#include "pressed_keys_manager.hpp"
#include "udev_device_monitor.hpp"
#include <array>
#include <atomic>
#include <cerrno>
#include <fcntl.h>
#include <libevdev/libevdev.h>
#include <linux/input.h>
#include <memory>
#include <nod/nod.hpp>
#include <poll.h>
#include <pqrs/dispatcher.hpp>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace krbn::linux_hid {

class evdev_device_entry final : public pqrs::dispatcher::extra::dispatcher_client,
                                 public std::enable_shared_from_this<evdev_device_entry> {
  pqrs::dispatcher::extra::dispatcher_client_constructor_exception_guard dispatcher_client_constructor_guard_{*this};

public:
  nod::signal<void(evdev_device_entry&,
                   event_queue::not_null_entries_ptr_t,
                   bool seized)>
      hid_values_arrived;

  evdev_device_entry(const evdev_device_entry&) = delete;

  evdev_device_entry(linux_device_info info,
                     pqrs::not_null_shared_ptr_t<const core_configuration::core_configuration> core_configuration)
      : info_(std::move(info)),
        core_configuration_(std::move(core_configuration)),
        pressed_keys_manager_(std::make_shared<pressed_keys_manager>()) {
    dispatcher_client_constructor_guard_.initialize();
  }

  ~evdev_device_entry() override {
    stop_reader();
    detach_from_dispatcher();
  }

  [[nodiscard]] device_id get_device_id() const {
    return info_.id;
  }

  [[nodiscard]] pqrs::not_null_shared_ptr_t<device_properties> get_device_properties() const {
    return info_.properties;
  }

  [[nodiscard]] bool seized() const {
    return seized_.load();
  }

  [[nodiscard]] bool is_ignored_device() const {
    if (temporarily_ignored_) {
      return true;
    }
    auto d = core_configuration_->get_selected_profile().get_device(info_.properties->get_device_identifiers());
    return d->get_ignore();
  }

  [[nodiscard]] bool is_disable_built_in_keyboard_if_exists() const {
    auto d = core_configuration_->get_selected_profile().get_device(info_.properties->get_device_identifiers());
    return d->get_disable_built_in_keyboard_if_exists();
  }

  void set_core_configuration(pqrs::not_null_shared_ptr_t<const core_configuration::core_configuration> c) {
    core_configuration_ = std::move(c);
  }

  void set_temporarily_ignore(bool value) {
    temporarily_ignored_ = value;
  }

  void set_disabled(bool value) {
    disabled_ = value;
  }

  [[nodiscard]] bool get_disabled() const {
    return disabled_;
  }

  [[nodiscard]] connected_device make_connected_device() const {
    return connected_device(info_.properties, connected_device_capabilities());
  }

  void async_start_grabbing() {
    if (running_.load() && seized_.load()) {
      return;
    }
    stop_reader();
    start_reader(true);
  }

  void async_start_observing() {
    if (running_.load() && !seized_.load()) {
      return;
    }
    stop_reader();
    start_reader(false);
  }

  void async_stop() {
    stop_reader();
  }

  void set_caps_lock_led(bool on) {
    int fd = fd_.load();
    if (fd < 0) {
      return;
    }
    struct input_event ev {};
    ev.type = EV_LED;
    ev.code = LED_CAPSL;
    ev.value = on ? 1 : 0;
    static_cast<void>(write(fd, &ev, sizeof(ev)));
  }

private:
  // Wait briefly until no keys are physically held down before EVIOCGRAB to prevent stuck keys.
  static void wait_until_keys_released(int fd) {
    std::array<uint8_t, (KEY_MAX + 7) / 8> key_bits{};
    for (int attempt = 0; attempt < 50; ++attempt) {
      key_bits.fill(0);
      if (ioctl(fd, EVIOCGKEY(key_bits.size()), key_bits.data()) < 0) {
        return;
      }
      bool any_pressed = false;
      for (uint8_t b : key_bits) {
        if (b != 0) {
          any_pressed = true;
          break;
        }
      }
      if (!any_pressed) {
        return;
      }
      usleep(20000); // 20ms, up to 1s total
    }
  }

  void start_reader(bool want_seize) {
    if (running_.exchange(true)) {
      return;
    }
    wakeup_fd_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    worker_ = std::thread([this, want_seize] {
      reader_loop(want_seize);
    });
  }

  void stop_reader() {
    if (!running_.exchange(false)) {
      return;
    }
    if (wakeup_fd_ >= 0) {
      uint64_t val = 1;
      static_cast<void>(write(wakeup_fd_, &val, sizeof(val)));
    }
    if (worker_.joinable()) {
      worker_.join();
    }
    if (wakeup_fd_ >= 0) {
      close(wakeup_fd_);
      wakeup_fd_ = -1;
    }
    seized_.store(false);
  }

  void reader_loop(bool want_seize) {
    // Keep the reader alive across a transient evdev HUP/ERR. A receiver can
    // recreate its event nodes without producing a complete udev remove/add
    // sequence, so retrying the same devnode is necessary for recovery.
    while (running_.load()) {
      int fd = open(info_.devnode.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
      if (fd < 0) {
        fd = open(info_.devnode.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
      }
      if (fd < 0) {
        if (!wait_for_retry()) {
          break;
        }
        continue;
      }

      struct libevdev* evdev = nullptr;
      if (libevdev_new_from_fd(fd, &evdev) != 0) {
        close(fd);
        if (!wait_for_retry()) {
          break;
        }
        continue;
      }

      bool grabbed = false;
      if (want_seize) {
        wait_until_keys_released(fd);
        if (libevdev_grab(evdev, LIBEVDEV_GRAB) == 0) {
          grabbed = true;
          logger::get_logger()->info("Grabbed device: {0} ({1})",
                                     type_safe::get(info_.properties->get_product()),
                                     info_.devnode);
        } else {
          logger::get_logger()->warn("Failed to grab {0}: errno={1}", info_.devnode, errno);
        }
      }

      fd_.store(fd);
      seized_.store(grabbed);
      const auto reader_generation = reader_generation_.fetch_add(1) + 1;

      std::vector<pqrs::osx::iokit_hid_value> frame_values;
      int32_t hat0x = 0;
      int32_t hat0y = 0;
      int32_t hi_res_vwheel_accum = 0;
      int32_t hi_res_hwheel_accum = 0;

      while (running_.load()) {
      struct pollfd fds[2];
      fds[0].fd = fd;
      fds[0].events = POLLIN;
      fds[1].fd = wakeup_fd_;
      fds[1].events = POLLIN;

      int ret = poll(fds, 2, 500);
      if (!running_.load()) {
        break;
      }

        if (ret > 0 && (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL))) {
          break;
        }

        if (ret > 0 && (fds[0].revents & POLLIN)) {
        struct input_event ev {};
        int rc = 0;
        while ((rc = libevdev_next_event(evdev, LIBEVDEV_READ_FLAG_NORMAL, &ev)) == LIBEVDEV_READ_STATUS_SUCCESS ||
               rc == LIBEVDEV_READ_STATUS_SYNC) {
          auto ts = pqrs::osx::chrono::mach_absolute_time_point();

          if (ev.type == EV_KEY) {
            // Ignore kernel key repeat (ev.value == 2); virtual keyboard generates repeats
            if (ev.value == 2) {
              continue;
            }
            if (auto pair = evdev_hid_mapping::evdev_to_hid(ev.code)) {
              frame_values.emplace_back(ts, ev.value ? 1 : 0, pair->get_usage_page(), pair->get_usage(), 1, 0);
            } else if (ev.code >= BTN_MOUSE && ev.code < BTN_MOUSE + 32) {
              auto btn_usage = pqrs::hid::usage::value_t(static_cast<uint32_t>(ev.code - BTN_MOUSE + 1));
              frame_values.emplace_back(ts, ev.value ? 1 : 0, pqrs::hid::usage_page::button, btn_usage, 1, 0);
            }
          } else if (ev.type == EV_REL) {
            if (ev.code == REL_X) {
              frame_values.emplace_back(ts, ev.value,
                                        pqrs::hid::usage_page::generic_desktop,
                                        pqrs::hid::usage::generic_desktop::x,
                                        127, -127);
            } else if (ev.code == REL_Y) {
              frame_values.emplace_back(ts, ev.value,
                                        pqrs::hid::usage_page::generic_desktop,
                                        pqrs::hid::usage::generic_desktop::y,
                                        127, -127);
            } else if (ev.code == REL_WHEEL) {
              frame_values.emplace_back(ts, ev.value,
                                        pqrs::hid::usage_page::generic_desktop,
                                        pqrs::hid::usage::generic_desktop::wheel,
                                        127, -127);
            } else if (ev.code == REL_HWHEEL) {
              frame_values.emplace_back(ts, ev.value,
                                        pqrs::hid::usage_page::consumer,
                                        pqrs::hid::usage::consumer::ac_pan,
                                        127, -127);
            } else if (ev.code == REL_WHEEL_HI_RES && !libevdev_has_event_code(evdev, EV_REL, REL_WHEEL)) {
              hi_res_vwheel_accum += ev.value;
              int32_t notches = hi_res_vwheel_accum / 120;
              if (notches != 0) {
                hi_res_vwheel_accum -= notches * 120;
                frame_values.emplace_back(ts, notches,
                                          pqrs::hid::usage_page::generic_desktop,
                                          pqrs::hid::usage::generic_desktop::wheel,
                                          127, -127);
              }
            } else if (ev.code == REL_HWHEEL_HI_RES && !libevdev_has_event_code(evdev, EV_REL, REL_HWHEEL)) {
              hi_res_hwheel_accum += ev.value;
              int32_t notches = hi_res_hwheel_accum / 120;
              if (notches != 0) {
                hi_res_hwheel_accum -= notches * 120;
                frame_values.emplace_back(ts, notches,
                                          pqrs::hid::usage_page::consumer,
                                          pqrs::hid::usage::consumer::ac_pan,
                                          127, -127);
              }
            }
          } else if (ev.type == EV_ABS && info_.properties->get_device_identifiers().get_is_game_pad()) {
            if (ev.code == ABS_HAT0X || ev.code == ABS_HAT0Y) {
              if (ev.code == ABS_HAT0X) {
                hat0x = ev.value;
              } else {
                hat0y = ev.value;
              }
              // Map (hat0x, hat0y) to HID hat_switch 0..7 (8 = neutral)
              int64_t hat_val = 8;
              if (hat0y < 0 && hat0x == 0) hat_val = 0;
              else if (hat0y < 0 && hat0x > 0) hat_val = 1;
              else if (hat0y == 0 && hat0x > 0) hat_val = 2;
              else if (hat0y > 0 && hat0x > 0) hat_val = 3;
              else if (hat0y > 0 && hat0x == 0) hat_val = 4;
              else if (hat0y > 0 && hat0x < 0) hat_val = 5;
              else if (hat0y == 0 && hat0x < 0) hat_val = 6;
              else if (hat0y < 0 && hat0x < 0) hat_val = 7;

              frame_values.emplace_back(ts, hat_val,
                                        pqrs::hid::usage_page::generic_desktop,
                                        pqrs::hid::usage::generic_desktop::hat_switch,
                                        7, 0);
            }
          } else if (ev.type == EV_SYN && ev.code == SYN_REPORT) {
            if (!frame_values.empty()) {
              auto values_copy = std::make_shared<std::vector<pqrs::osx::iokit_hid_value>>(std::move(frame_values));
              frame_values.clear();
              bool currently_seized = grabbed;
              auto self = shared_from_this();
              enqueue_to_dispatcher([self, values_copy, currently_seized, reader_generation] {
                self->dispatch_hid_values(*values_copy, currently_seized, reader_generation);
              });
            }
          }
        }
        }
      }

      // Flush any held output before the physical reader disappears. This is
      // required for delayed actions and lazy modifiers to recover cleanly
      // after a keyboard or mouse reconnects.
      // An intentional stop is followed by a lifecycle event from the
      // grabber, which performs the full device-ungrab cleanup. Emit the
      // lighter release event only for an unexpected HUP/ERR while the entry
      // remains alive and is about to retry the node.
      if (grabbed && running_.load()) {
        dispatch_device_keys_and_pointing_buttons_are_released();
        pressed_keys_manager_->clear();
      }
      if (grabbed) {
        libevdev_grab(evdev, LIBEVDEV_UNGRAB);
      }
      fd_.store(-1);
      seized_.store(false);
      libevdev_free(evdev);
      close(fd);
    }
  }

  bool wait_for_retry() const {
    if (!running_.load()) {
      return false;
    }
    struct pollfd pfd {.fd = wakeup_fd_, .events = POLLIN, .revents = 0};
    if (pfd.fd < 0) {
      usleep(100000);
      return running_.load();
    }
    static_cast<void>(poll(&pfd, 1, 500));
    return running_.load();
  }

  void dispatch_device_keys_and_pointing_buttons_are_released() {
    auto entries = std::make_shared<std::vector<event_queue::not_null_const_entry_ptr_t>>();
    auto event = event_queue::event::make_device_keys_and_pointing_buttons_are_released_event();
    entries->push_back(std::make_shared<event_queue::entry>(event_queue::entry::parameters{
        .device_id = info_.id,
        .event_time_stamp = event_queue::event_time_stamp(pqrs::osx::chrono::mach_absolute_time_point()),
        .event = event,
        .event_type = event_type::single,
        .state = event_queue::state::virtual_event,
    }));
    auto self = shared_from_this();
    const auto reader_generation = reader_generation_.load();
    enqueue_to_dispatcher([self, entries, reader_generation] {
      if (!self->running_.load() || reader_generation != self->reader_generation_.load()) {
        return;
      }
      self->hid_values_arrived(*self, entries, true);
    });
  }

  void dispatch_hid_values(const std::vector<pqrs::osx::iokit_hid_value>& hid_values,
                           bool seized,
                           uint64_t reader_generation) {
    // A reader callback can outlive a physical device removal in the shared
    // dispatcher queue. Do not reintroduce stale input after the reader stops
    // or after the same entry has opened a replacement event node.
    if (!seized || !running_.load() || !seized_.load() ||
        reader_generation != reader_generation_.load()) {
      return;
    }

    auto d = core_configuration_->get_selected_profile().get_device(info_.properties->get_device_identifiers());
    auto entries = event_queue::utility::make_entries(
        info_.properties,
        hid_values,
        {
            .pointing_motion_xy_multiplier = d->get_pointing_motion_xy_multiplier(),
            .pointing_motion_wheels_multiplier = d->get_pointing_motion_wheels_multiplier(),
        });

    entries = event_queue::utility::insert_device_keys_and_pointing_buttons_are_released_event(
        entries,
        info_.id,
        pressed_keys_manager_);

    if (!entries->empty()) {
      hid_values_arrived(*this, entries, seized);
    }
  }

  linux_device_info info_;
  pqrs::not_null_shared_ptr_t<const core_configuration::core_configuration> core_configuration_;
  pqrs::not_null_shared_ptr_t<pressed_keys_manager> pressed_keys_manager_;
  std::atomic<bool> running_{false};
  std::atomic<bool> seized_{false};
  std::atomic<uint64_t> reader_generation_{0};
  std::atomic<int> fd_{-1};
  int wakeup_fd_{-1};
  std::thread worker_;
  bool temporarily_ignored_{false};
  bool disabled_{false};
};

} // namespace krbn::linux_hid
