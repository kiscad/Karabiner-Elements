#pragma once

// Linux libudev + libevdev physical input device monitor and hotplug manager.

#include "device_properties.hpp"
#include "logger.hpp"
#include "logitech_hidpp_device_name.hpp"
#include <atomic>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <functional>
#include <libevdev/libevdev.h>
#include <libudev.h>
#include <memory>
#include <nod/nod.hpp>
#include <optional>
#include <poll.h>
#include <pqrs/dispatcher.hpp>
#include <string>
#include <sys/eventfd.h>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>

namespace krbn::linux_hid {

struct linux_device_info final {
  device_id id{0};
  std::string devnode;     // e.g. /dev/input/event3
  std::string syspath;     // udev syspath
  std::string hidraw_path; // optional paired /dev/hidrawX for Logitech HID++
  pqrs::not_null_shared_ptr_t<device_properties> properties;
};

class udev_device_monitor final : public pqrs::dispatcher::extra::dispatcher_client {
  pqrs::dispatcher::extra::dispatcher_client_constructor_exception_guard dispatcher_client_constructor_guard_{*this};

public:
  nod::signal<void(const linux_device_info&)> device_matched;
  nod::signal<void(device_id)> device_terminated;

  udev_device_monitor(const udev_device_monitor&) = delete;

  udev_device_monitor() {
    dispatcher_client_constructor_guard_.initialize();
  }

  ~udev_device_monitor() override {
    stop_thread();
    detach_from_dispatcher();
  }

  void async_start() {
    if (running_.exchange(true)) {
      return;
    }

    wakeup_fd_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    worker_ = std::thread([this] {
      run_loop();
    });
  }

private:
  void stop_thread() {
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
  }

  static std::string bustype_to_transport(uint16_t bustype) {
    switch (bustype) {
      case BUS_USB:
        return "USB";
      case BUS_BLUETOOTH:
        return "Bluetooth";
      case BUS_I2C:
        return "I2C";
      case BUS_I8042:
        return "PS/2";
      case BUS_SPI:
        return "SPI";
      case BUS_VIRTUAL:
        return "Virtual";
      default:
        return "Unknown";
    }
  }

  static std::string find_paired_hidraw(struct udev* udev, struct udev_device* input_dev) {
    struct udev_device* hid_parent = udev_device_get_parent_with_subsystem_devtype(input_dev, "hid", nullptr);
    if (!hid_parent) {
      return "";
    }
    const char* hid_syspath = udev_device_get_syspath(hid_parent);
    if (!hid_syspath) {
      return "";
    }

    struct udev_enumerate* en = udev_enumerate_new(udev);
    if (!en) {
      return "";
    }
    udev_enumerate_add_match_subsystem(en, "hidraw");
    udev_enumerate_add_match_parent(en, hid_parent);
    udev_enumerate_scan_devices(en);

    std::string result;
    struct udev_list_entry* entry = nullptr;
    udev_list_entry_foreach(entry, udev_enumerate_get_list_entry(en)) {
      const char* path = udev_list_entry_get_name(entry);
      if (struct udev_device* raw = udev_device_new_from_syspath(udev, path)) {
        if (const char* node = udev_device_get_devnode(raw)) {
          result = node;
        }
        udev_device_unref(raw);
        if (!result.empty()) {
          break;
        }
      }
    }
    udev_enumerate_unref(en);
    return result;
  }

  std::optional<linux_device_info> inspect_device(struct udev* udev, struct udev_device* dev) {
    const char* devnode = udev_device_get_devnode(dev);
    const char* syspath = udev_device_get_syspath(dev);
    if (!devnode || !syspath) {
      return std::nullopt;
    }

    std::string node_str(devnode);
    if (node_str.find("/dev/input/event") != 0) {
      return std::nullopt;
    }

    int fd = open(devnode, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
      return std::nullopt;
    }

    struct libevdev* evdev = nullptr;
    if (libevdev_new_from_fd(fd, &evdev) != 0) {
      close(fd);
      return std::nullopt;
    }

    std::string name = libevdev_get_name(evdev) ? libevdev_get_name(evdev) : "";
    std::string phys = libevdev_get_phys(evdev) ? libevdev_get_phys(evdev) : "";
    std::string uniq = libevdev_get_uniq(evdev) ? libevdev_get_uniq(evdev) : "";
    uint16_t vendor = static_cast<uint16_t>(libevdev_get_id_vendor(evdev));
    uint16_t product = static_cast<uint16_t>(libevdev_get_id_product(evdev));
    uint16_t bustype = static_cast<uint16_t>(libevdev_get_id_bustype(evdev));

    // Skip our own virtual uinput devices
    if (name.starts_with("Karabiner VirtualHIDKeyboard") ||
        name.starts_with("Karabiner VirtualHIDPointing")) {
      libevdev_free(evdev);
      close(fd);
      return std::nullopt;
    }

    bool has_ev_key = libevdev_has_event_type(evdev, EV_KEY);
    bool has_ev_rel = libevdev_has_event_type(evdev, EV_REL);
    bool has_ev_abs = libevdev_has_event_type(evdev, EV_ABS);

    bool is_keyboard = has_ev_key &&
                       (libevdev_has_event_code(evdev, EV_KEY, KEY_A) ||
                        libevdev_has_event_code(evdev, EV_KEY, KEY_ENTER) ||
                        libevdev_has_event_code(evdev, EV_KEY, KEY_SPACE));
    bool is_pointing = (has_ev_rel && (libevdev_has_event_code(evdev, EV_REL, REL_X) ||
                                       libevdev_has_event_code(evdev, EV_REL, REL_Y))) ||
                       (has_ev_key && libevdev_has_event_code(evdev, EV_KEY, BTN_LEFT) &&
                        !libevdev_has_event_code(evdev, EV_ABS, ABS_MT_POSITION_X));
    bool is_gamepad = has_ev_key &&
                      (libevdev_has_event_code(evdev, EV_KEY, BTN_SOUTH) ||
                       libevdev_has_event_code(evdev, EV_KEY, BTN_GAMEPAD) ||
                       libevdev_has_event_code(evdev, EV_KEY, BTN_TRIGGER));
    bool is_consumer = !is_keyboard && !is_pointing && !is_gamepad && has_ev_key &&
                       (libevdev_has_event_code(evdev, EV_KEY, KEY_VOLUMEUP) ||
                        libevdev_has_event_code(evdev, EV_KEY, KEY_PLAYPAUSE) ||
                        libevdev_has_event_code(evdev, EV_KEY, KEY_MUTE));

    libevdev_free(evdev);
    close(fd);

    if (!is_keyboard && !is_pointing && !is_gamepad && !is_consumer) {
      return std::nullopt;
    }

    auto dev_id = device_id(++next_device_id_);
    uint64_t loc_hash = std::hash<std::string>{}(phys.empty() ? node_str : phys);

    std::string manufacturer;
    if (const char* m = udev_device_get_property_value(dev, "ID_VENDOR_FROM_DATABASE")) {
      manufacturer = m;
    } else if (const char* m2 = udev_device_get_property_value(dev, "ID_VENDOR")) {
      manufacturer = m2;
    }

    // Resolve real paired device model name for Logitech Bolt / Unifying / Lightspeed receivers
    if (logitech_hidpp_device_name_resolver::is_logitech_receiver(vendor, product)) {
      if (const char* usb_path = udev_device_get_syspath(
              udev_device_get_parent_with_subsystem_devtype(dev, "usb", "usb_device"))) {
        std::string key(usb_path);
        auto it = logitech_receiver_cache_.find(key);
        if (it == logitech_receiver_cache_.end()) {
          it = logitech_receiver_cache_.emplace(
              key, logitech_hidpp_device_name_resolver::query_paired_devices(udev, dev)).first;
        }
        if (auto resolved = logitech_hidpp_device_name_resolver::pick_best_name(it->second, is_keyboard, is_pointing)) {
          if (name.find(*resolved) == std::string::npos) {
            std::string suffix;
            if (is_pointing && !is_keyboard) {
              suffix = " (Mouse)";
            } else if (is_keyboard && !is_pointing) {
              suffix = " (Keyboard)";
            }
            name = *resolved + suffix;
          }
        }
      }
    }

    auto props = std::make_shared<device_properties>(device_properties::initialization_parameters{
        .device_id = dev_id,
        .vendor_id = pqrs::hid::vendor_id::value_t(vendor),
        .product_id = pqrs::hid::product_id::value_t(product),
        .location_id = location_id(loc_hash & 0xffffffffULL),
        .manufacturer = pqrs::hid::manufacturer_string::value_t(manufacturer),
        .product = pqrs::hid::product_string::value_t(name),
        .serial_number = uniq,
        .transport = bustype_to_transport(bustype),
        .device_address = uniq,
        .is_keyboard = is_keyboard,
        .is_pointing_device = is_pointing,
        .is_game_pad = is_gamepad,
        .is_consumer = is_consumer,
    });

    return linux_device_info{
        .id = dev_id,
        .devnode = node_str,
        .syspath = syspath,
        .hidraw_path = find_paired_hidraw(udev, dev),
        .properties = props,
    };
  }

  void run_loop() {
    struct udev* udev = udev_new();
    if (!udev) {
      logger::get_logger()->error("udev_new failed");
      return;
    }

    // Hotplug monitor
    struct udev_monitor* mon = udev_monitor_new_from_netlink(udev, "udev");
    if (!mon) {
      udev_unref(udev);
      return;
    }
    udev_monitor_filter_add_match_subsystem_devtype(mon, "input", nullptr);
    if (udev_monitor_enable_receiving(mon) < 0) {
      udev_monitor_unref(mon);
      udev_unref(udev);
      return;
    }
    int mon_fd = udev_monitor_get_fd(mon);

    // Install the netlink monitor before the first enumeration. This closes the
    // startup race where a device can be added or removed between enumeration
    // and monitor creation.
    reconcile_devices(udev);

    while (running_.load()) {
      struct pollfd fds[2];
      fds[0].fd = mon_fd;
      fds[0].events = POLLIN;
      fds[1].fd = wakeup_fd_;
      fds[1].events = POLLIN;

      int ret = poll(fds, 2, 1000);
      if (!running_.load()) {
        break;
      }

      // udev netlink is a best-effort notification channel. A short periodic
      // reconciliation repairs dropped add/remove events and handles event
      // nodes that are recreated during a receiver reconnect.
      if (ret == 0) {
        reconcile_devices(udev);
      }

      if (ret > 0 && (fds[0].revents & POLLIN)) {
        // Drain all queued notifications before polling again. Reconnects can
        // generate several input nodes in one burst.
        while (struct udev_device* dev = udev_monitor_receive_device(mon)) {
          const char* action = udev_device_get_action(dev);
          const char* syspath = udev_device_get_syspath(dev);
          if (action && syspath) {
            std::string act(action);
            std::string sp(syspath);
            if (act == "add") {
              const char* node = udev_device_get_devnode(dev);
              auto existing_id = syspath_to_id_.find(sp);
              auto existing_node = syspath_to_devnode_.find(sp);
              if (existing_id != syspath_to_id_.end() &&
                  (existing_node == syspath_to_devnode_.end() || !node || existing_node->second != node)) {
                auto old_id = existing_id->second;
                syspath_to_id_.erase(existing_id);
                if (existing_node != syspath_to_devnode_.end()) {
                  syspath_to_devnode_.erase(existing_node);
                }
                enqueue_to_dispatcher([this, old_id] {
                  device_terminated(old_id);
                });
              }
              if (!syspath_to_id_.contains(sp)) {
                if (auto info = inspect_device(udev, dev)) {
                  syspath_to_id_[sp] = info->id;
                  syspath_to_devnode_[sp] = info->devnode;
                  enqueue_to_dispatcher([this, info = *info] {
                    device_matched(info);
                  });
                }
              }
            } else if (act == "remove") {
              if (auto it = syspath_to_id_.find(sp); it != syspath_to_id_.end()) {
                auto id = it->second;
                syspath_to_id_.erase(it);
                syspath_to_devnode_.erase(sp);
                enqueue_to_dispatcher([this, id] {
                  device_terminated(id);
                });
              }
            }
          }
          udev_device_unref(dev);
        }
      }
    }

    udev_monitor_unref(mon);
    udev_unref(udev);
  }

  // Reconcile the set of recognized event nodes with udev's current state.
  // Notifications may be lost when a receiver removes several child input
  // interfaces at once, so correctness cannot depend on the netlink stream
  // alone.
  void reconcile_devices(struct udev* udev) {
    std::unordered_set<std::string> seen;
    bool enumeration_succeeded = false;

    if (struct udev_enumerate* en = udev_enumerate_new(udev)) {
      udev_enumerate_add_match_subsystem(en, "input");
      if (udev_enumerate_scan_devices(en) >= 0) {
        enumeration_succeeded = true;
        struct udev_list_entry* entry = nullptr;
        udev_list_entry_foreach(entry, udev_enumerate_get_list_entry(en)) {
          const char* path = udev_list_entry_get_name(entry);
          if (!path) {
            continue;
          }
          if (struct udev_device* dev = udev_device_new_from_syspath(udev, path)) {
            const char* syspath = udev_device_get_syspath(dev);
            if (syspath) {
              std::string sp(syspath);
              if (auto it = syspath_to_id_.find(sp); it != syspath_to_id_.end()) {
                const char* current_node = udev_device_get_devnode(dev);
                auto tracked_node = syspath_to_devnode_.find(sp);
                const bool node_changed = !current_node ||
                                          tracked_node == syspath_to_devnode_.end() ||
                                          tracked_node->second != current_node;
                if (node_changed) {
                  auto old_id = it->second;
                  syspath_to_id_.erase(it);
                  syspath_to_devnode_.erase(sp);
                  enqueue_to_dispatcher([this, old_id] {
                    device_terminated(old_id);
                  });
                  if (auto info = inspect_device(udev, dev)) {
                    seen.insert(info->syspath);
                    syspath_to_id_[info->syspath] = info->id;
                    syspath_to_devnode_[info->syspath] = info->devnode;
                    enqueue_to_dispatcher([this, info = *info] {
                      device_matched(info);
                    });
                  }
                } else {
                  seen.insert(sp);
                }
              } else if (auto info = inspect_device(udev, dev)) {
                seen.insert(info->syspath);
                syspath_to_id_[info->syspath] = info->id;
                syspath_to_devnode_[info->syspath] = info->devnode;
                enqueue_to_dispatcher([this, info = *info] {
                  device_matched(info);
                });
              }
            }
            udev_device_unref(dev);
          }
        }
      }
      udev_enumerate_unref(en);
    }

    // An enumeration failure is an observation failure, not evidence that all
    // current devices disappeared. Keep the existing entries and retry later.
    if (!enumeration_succeeded) {
      return;
    }

    for (auto it = syspath_to_id_.begin(); it != syspath_to_id_.end();) {
      if (seen.contains(it->first)) {
        ++it;
        continue;
      }

      auto id = it->second;
      syspath_to_devnode_.erase(it->first);
      it = syspath_to_id_.erase(it);
      enqueue_to_dispatcher([this, id] {
        device_terminated(id);
      });
    }
  }

  std::atomic<bool> running_{false};
  std::atomic<uint64_t> next_device_id_{0};
  int wakeup_fd_{-1};
  std::thread worker_;
  std::unordered_map<std::string, device_id> syspath_to_id_;
  std::unordered_map<std::string, std::string> syspath_to_devnode_;
  std::unordered_map<std::string, std::vector<logitech_hidpp_device_name_resolver::paired_device_info>> logitech_receiver_cache_;
};

} // namespace krbn::linux_hid
