#pragma once

// Linux /dev/uinput virtual keyboard and virtual pointing device backend.
// Implements pqrs::karabiner::driverkit::virtual_hid_device_service::client so that
// post_event_to_virtual_devices works unchanged on Linux.

#include "evdev_hid_mapping.hpp"
#include "logger.hpp"
#include <atomic>
#include <cstring>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <mutex>
#include <nod/nod.hpp>
#include <poll.h>
#include <pqrs/dispatcher.hpp>
#include <pqrs/karabiner/driverkit/virtual_hid_device_service.hpp>
#include <thread>
#include <unistd.h>
#include <unordered_set>
#include <vector>

namespace krbn::linux_hid {

class uinput_report_differ final {
public:
  struct key_event {
    uint16_t code;
    int32_t value; // 1 = down, 0 = up
  };

  std::vector<key_event> diff_keyboard(
      const pqrs::karabiner::driverkit::virtual_hid_device_driver::hid_report::keyboard_input& report) {
    using mod = pqrs::karabiner::driverkit::virtual_hid_device_driver::hid_report::modifier;

    std::unordered_set<uint16_t> next_pressed;
    for (auto m : {mod::left_control, mod::left_shift, mod::left_option, mod::left_command,
                   mod::right_control, mod::right_shift, mod::right_option, mod::right_command}) {
      if (report.modifiers.exists(m)) {
        if (auto code = evdev_hid_mapping::modifier_to_evdev(m)) {
          next_pressed.insert(*code);
        }
      }
    }

    for (uint16_t k : report.keys.get_raw_value()) {
      if (k == 0) {
        continue;
      }
      if (auto code = evdev_hid_mapping::hid_to_evdev(
              pqrs::hid::usage_page::keyboard_or_keypad,
              pqrs::hid::usage::value_t(k))) {
        next_pressed.insert(*code);
      }
    }

    return diff_sets(pressed_keyboard_, next_pressed);
  }

  std::vector<key_event> diff_keys(
      pqrs::hid::usage_page::value_t usage_page,
      const pqrs::karabiner::driverkit::virtual_hid_device_driver::hid_report::keys& keys,
      std::unordered_set<uint16_t>& current_set) {
    std::unordered_set<uint16_t> next_pressed;
    for (uint16_t k : keys.get_raw_value()) {
      if (k == 0) {
        continue;
      }
      if (auto code = evdev_hid_mapping::hid_to_evdev(usage_page, pqrs::hid::usage::value_t(k))) {
        next_pressed.insert(*code);
      }
    }
    return diff_sets(current_set, next_pressed);
  }

  std::vector<key_event> diff_consumer(
      const pqrs::karabiner::driverkit::virtual_hid_device_driver::hid_report::consumer_input& report) {
    return diff_keys(pqrs::hid::usage_page::consumer, report.keys, pressed_consumer_);
  }

  std::vector<key_event> diff_apple_top_case(
      const pqrs::karabiner::driverkit::virtual_hid_device_driver::hid_report::apple_vendor_top_case_input& report) {
    return diff_keys(pqrs::hid::usage_page::apple_vendor_top_case, report.keys, pressed_apple_top_case_);
  }

  std::vector<key_event> diff_apple_keyboard(
      const pqrs::karabiner::driverkit::virtual_hid_device_driver::hid_report::apple_vendor_keyboard_input& report) {
    return diff_keys(pqrs::hid::usage_page::apple_vendor_keyboard, report.keys, pressed_apple_keyboard_);
  }

  std::vector<key_event> diff_generic_desktop(
      const pqrs::karabiner::driverkit::virtual_hid_device_driver::hid_report::generic_desktop_input& report) {
    return diff_keys(pqrs::hid::usage_page::generic_desktop, report.keys, pressed_generic_desktop_);
  }

  std::vector<key_event> diff_pointing_buttons(
      const pqrs::karabiner::driverkit::virtual_hid_device_driver::hid_report::buttons& buttons) {
    std::unordered_set<uint16_t> next_pressed;
    for (uint8_t b = 1; b <= 8; ++b) {
      if (buttons.exists(b)) {
        if (auto code = evdev_hid_mapping::pointing_button_to_evdev(b)) {
          next_pressed.insert(*code);
        }
      }
    }
    return diff_sets(pressed_buttons_, next_pressed);
  }

  std::vector<key_event> release_all_keyboard() {
    std::vector<key_event> events;
    for (auto* s : {&pressed_keyboard_, &pressed_consumer_, &pressed_apple_top_case_,
                    &pressed_apple_keyboard_, &pressed_generic_desktop_}) {
      for (uint16_t code : *s) {
        events.push_back({code, 0});
      }
      s->clear();
    }
    return events;
  }

  std::vector<key_event> release_all_pointing() {
    std::vector<key_event> events;
    for (uint16_t code : pressed_buttons_) {
      events.push_back({code, 0});
    }
    pressed_buttons_.clear();
    return events;
  }

private:
  static std::vector<key_event> diff_sets(std::unordered_set<uint16_t>& current,
                                          const std::unordered_set<uint16_t>& next) {
    std::vector<key_event> events;
    for (uint16_t code : current) {
      if (!next.contains(code)) {
        events.push_back({code, 0});
      }
    }
    for (uint16_t code : next) {
      if (!current.contains(code)) {
        events.push_back({code, 1});
      }
    }
    current = next;
    return events;
  }

  std::unordered_set<uint16_t> pressed_keyboard_;
  std::unordered_set<uint16_t> pressed_consumer_;
  std::unordered_set<uint16_t> pressed_apple_top_case_;
  std::unordered_set<uint16_t> pressed_apple_keyboard_;
  std::unordered_set<uint16_t> pressed_generic_desktop_;
  std::unordered_set<uint16_t> pressed_buttons_;
};

class uinput_virtual_hid_device_client final
    : public pqrs::karabiner::driverkit::virtual_hid_device_service::client,
      public pqrs::dispatcher::extra::dispatcher_client {
  pqrs::dispatcher::extra::dispatcher_client_constructor_exception_guard dispatcher_client_constructor_guard_{*this};

public:
  nod::signal<void(bool)> caps_lock_led_changed;

  uinput_virtual_hid_device_client() {
    dispatcher_client_constructor_guard_.initialize();
  }

  ~uinput_virtual_hid_device_client() override {
    stop_led_thread();
    detach_from_dispatcher([this] {
      destroy_keyboard();
      destroy_pointing();
    });
  }

  void async_start() override {
    enqueue_to_dispatcher([this] {
      driver_activated(true);
      driver_connected(true);
      driver_version_mismatched(false);
      connected();
    });
  }

  void async_stop() override {
    stop_led_thread();
    enqueue_to_dispatcher([this] {
      destroy_keyboard();
      destroy_pointing();
      closed();
    });
  }

  void async_virtual_hid_keyboard_initialize(
      const pqrs::karabiner::driverkit::virtual_hid_device_service::virtual_hid_keyboard_parameters&) override {
    enqueue_to_dispatcher([this] {
      if (keyboard_fd_ < 0) {
        if (create_keyboard()) {
          start_led_thread();
          virtual_hid_keyboard_ready(true);
        } else {
          virtual_hid_keyboard_ready(false);
        }
      } else {
        virtual_hid_keyboard_ready(true);
      }
    });
  }

  void async_virtual_hid_keyboard_terminate() override {
    stop_led_thread();
    enqueue_to_dispatcher([this] {
      destroy_keyboard();
      virtual_hid_keyboard_ready(false);
    });
  }

  void async_virtual_hid_keyboard_reset() override {
    enqueue_to_dispatcher([this] {
      std::lock_guard<std::mutex> lock(mutex_);
      emit_key_events_locked(keyboard_fd_, differ_.release_all_keyboard());
    });
  }

  void async_virtual_hid_pointing_initialize() override {
    enqueue_to_dispatcher([this] {
      if (pointing_fd_ < 0) {
        if (create_pointing()) {
          virtual_hid_pointing_ready(true);
        } else {
          virtual_hid_pointing_ready(false);
        }
      } else {
        virtual_hid_pointing_ready(true);
      }
    });
  }

  void async_virtual_hid_pointing_terminate() override {
    enqueue_to_dispatcher([this] {
      destroy_pointing();
      virtual_hid_pointing_ready(false);
    });
  }

  void async_virtual_hid_pointing_reset() override {
    enqueue_to_dispatcher([this] {
      std::lock_guard<std::mutex> lock(mutex_);
      emit_key_events_locked(pointing_fd_, differ_.release_all_pointing());
    });
  }

  void async_post_report(
      const pqrs::karabiner::driverkit::virtual_hid_device_driver::hid_report::keyboard_input& report) override {
    std::lock_guard<std::mutex> lock(mutex_);
    emit_key_events_locked(keyboard_fd_, differ_.diff_keyboard(report));
  }

  void async_post_report(
      const pqrs::karabiner::driverkit::virtual_hid_device_driver::hid_report::consumer_input& report) override {
    std::lock_guard<std::mutex> lock(mutex_);
    emit_key_events_locked(keyboard_fd_, differ_.diff_consumer(report));
  }

  void async_post_report(
      const pqrs::karabiner::driverkit::virtual_hid_device_driver::hid_report::apple_vendor_top_case_input& report) override {
    std::lock_guard<std::mutex> lock(mutex_);
    emit_key_events_locked(keyboard_fd_, differ_.diff_apple_top_case(report));
  }

  void async_post_report(
      const pqrs::karabiner::driverkit::virtual_hid_device_driver::hid_report::apple_vendor_keyboard_input& report) override {
    std::lock_guard<std::mutex> lock(mutex_);
    emit_key_events_locked(keyboard_fd_, differ_.diff_apple_keyboard(report));
  }

  void async_post_report(
      const pqrs::karabiner::driverkit::virtual_hid_device_driver::hid_report::generic_desktop_input& report) override {
    std::lock_guard<std::mutex> lock(mutex_);
    emit_key_events_locked(keyboard_fd_, differ_.diff_generic_desktop(report));
  }

  void async_post_report(
      const pqrs::karabiner::driverkit::virtual_hid_device_driver::hid_report::pointing_input& report) override {
    std::lock_guard<std::mutex> lock(mutex_);
    if (pointing_fd_ < 0) {
      return;
    }

    bool emitted = false;
    auto btn_events = differ_.diff_pointing_buttons(report.buttons);
    for (const auto& ev : btn_events) {
      write_event_locked(pointing_fd_, EV_KEY, ev.code, ev.value);
      emitted = true;
    }
    if (report.x != 0) {
      write_event_locked(pointing_fd_, EV_REL, REL_X, report.x);
      emitted = true;
    }
    if (report.y != 0) {
      write_event_locked(pointing_fd_, EV_REL, REL_Y, report.y);
      emitted = true;
    }
    if (report.vertical_wheel != 0) {
      write_event_locked(pointing_fd_, EV_REL, REL_WHEEL, report.vertical_wheel);
      emitted = true;
    }
    if (report.horizontal_wheel != 0) {
      write_event_locked(pointing_fd_, EV_REL, REL_HWHEEL, report.horizontal_wheel);
      emitted = true;
    }
    if (emitted) {
      write_event_locked(pointing_fd_, EV_SYN, SYN_REPORT, 0);
    }
  }

private:
  bool create_keyboard() {
    std::lock_guard<std::mutex> lock(mutex_);
    int fd = open("/dev/uinput", O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
      logger::get_logger()->error("Failed to open /dev/uinput for virtual keyboard: errno={0}", errno);
      return false;
    }

    ioctl(fd, UI_SET_EVBIT, EV_KEY);
    ioctl(fd, UI_SET_EVBIT, EV_SYN);
    ioctl(fd, UI_SET_EVBIT, EV_LED);
    ioctl(fd, UI_SET_EVBIT, EV_REP);

    for (const auto& e : evdev_hid_mapping::table()) {
      if (e.evdev_code < BTN_MISC) {
        ioctl(fd, UI_SET_KEYBIT, e.evdev_code);
      }
    }
    ioctl(fd, UI_SET_LEDBIT, LED_CAPSL);
    ioctl(fd, UI_SET_LEDBIT, LED_NUML);
    ioctl(fd, UI_SET_LEDBIT, LED_SCROLLL);

    struct uinput_setup usetup {};
    usetup.id.bustype = BUS_USB;
    usetup.id.vendor = 0x16c0;
    usetup.id.product = 0x27db;
    usetup.id.version = 1;
    std::strncpy(usetup.name, "Karabiner VirtualHIDKeyboard", UINPUT_MAX_NAME_SIZE - 1);

    if (ioctl(fd, UI_DEV_SETUP, &usetup) < 0 || ioctl(fd, UI_DEV_CREATE) < 0) {
      logger::get_logger()->error("Failed to create uinput virtual keyboard: errno={0}", errno);
      close(fd);
      return false;
    }

    keyboard_fd_ = fd;
    logger::get_logger()->info("Created uinput virtual keyboard: Karabiner VirtualHIDKeyboard");
    return true;
  }

  void destroy_keyboard() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (keyboard_fd_ >= 0) {
      emit_key_events_locked(keyboard_fd_, differ_.release_all_keyboard());
      ioctl(keyboard_fd_, UI_DEV_DESTROY);
      close(keyboard_fd_);
      keyboard_fd_ = -1;
    }
  }

  bool create_pointing() {
    std::lock_guard<std::mutex> lock(mutex_);
    int fd = open("/dev/uinput", O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
      logger::get_logger()->error("Failed to open /dev/uinput for virtual pointing: errno={0}", errno);
      return false;
    }

    ioctl(fd, UI_SET_EVBIT, EV_KEY);
    ioctl(fd, UI_SET_EVBIT, EV_REL);
    ioctl(fd, UI_SET_EVBIT, EV_SYN);

    for (uint16_t btn : {BTN_LEFT, BTN_RIGHT, BTN_MIDDLE, BTN_SIDE, BTN_EXTRA, BTN_FORWARD, BTN_BACK, BTN_TASK}) {
      ioctl(fd, UI_SET_KEYBIT, btn);
    }
    for (uint16_t rel : {REL_X, REL_Y, REL_WHEEL, REL_HWHEEL}) {
      ioctl(fd, UI_SET_RELBIT, rel);
    }

    struct uinput_setup usetup {};
    usetup.id.bustype = BUS_USB;
    usetup.id.vendor = 0x16c0;
    usetup.id.product = 0x27dc;
    usetup.id.version = 1;
    std::strncpy(usetup.name, "Karabiner VirtualHIDPointing", UINPUT_MAX_NAME_SIZE - 1);

    if (ioctl(fd, UI_DEV_SETUP, &usetup) < 0 || ioctl(fd, UI_DEV_CREATE) < 0) {
      logger::get_logger()->error("Failed to create uinput virtual pointing device: errno={0}", errno);
      close(fd);
      return false;
    }

    pointing_fd_ = fd;
    logger::get_logger()->info("Created uinput virtual pointing device: Karabiner VirtualHIDPointing");
    return true;
  }

  void destroy_pointing() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (pointing_fd_ >= 0) {
      emit_key_events_locked(pointing_fd_, differ_.release_all_pointing());
      ioctl(pointing_fd_, UI_DEV_DESTROY);
      close(pointing_fd_);
      pointing_fd_ = -1;
    }
  }

  void start_led_thread() {
    if (led_running_.exchange(true)) {
      return;
    }
    led_thread_ = std::thread([this] {
      while (led_running_.load()) {
        int fd = -1;
        {
          std::lock_guard<std::mutex> lock(mutex_);
          fd = keyboard_fd_;
        }
        if (fd < 0) {
          break;
        }
        struct pollfd pfd {.fd = fd, .events = POLLIN, .revents = 0};
        int ret = poll(&pfd, 1, 200);
        if (ret > 0 && (pfd.revents & POLLIN)) {
          struct input_event ev {};
          while (read(fd, &ev, sizeof(ev)) == sizeof(ev)) {
            if (ev.type == EV_LED && ev.code == LED_CAPSL) {
              bool on = (ev.value != 0);
              enqueue_to_dispatcher([this, on] {
                caps_lock_led_changed(on);
              });
            }
          }
        }
      }
    });
  }

  void stop_led_thread() {
    if (!led_running_.exchange(false)) {
      return;
    }
    if (led_thread_.joinable()) {
      led_thread_.join();
    }
  }

  void emit_key_events_locked(int fd, const std::vector<uinput_report_differ::key_event>& events) {
    if (fd < 0 || events.empty()) {
      return;
    }
    for (const auto& ev : events) {
      write_event_locked(fd, EV_KEY, ev.code, ev.value);
    }
    write_event_locked(fd, EV_SYN, SYN_REPORT, 0);
  }

  static void write_event_locked(int fd, uint16_t type, uint16_t code, int32_t value) {
    struct input_event ev {};
    ev.type = type;
    ev.code = code;
    ev.value = value;
    static_cast<void>(write(fd, &ev, sizeof(ev)));
  }

  std::mutex mutex_;
  int keyboard_fd_{-1};
  int pointing_fd_{-1};
  uinput_report_differ differ_;
  std::atomic<bool> led_running_{false};
  std::thread led_thread_;
};

} // namespace krbn::linux_hid
