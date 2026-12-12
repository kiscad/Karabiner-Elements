#pragma once

// Queries Logitech Bolt / Unifying / Lightspeed USB receivers over /dev/hidraw*
// using HID++ 2.0 (Feature 0x0005: DEVICE_NAME_TYPE) to discover the real paired
// device model names (e.g., "MX Master 4", "MX Keys S") instead of generic
// "Logitech USB Receiver Mouse" / "Logitech USB Receiver".

#include <array>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <libudev.h>
#include <optional>
#include <poll.h>
#include <string>
#include <unistd.h>
#include <vector>

namespace krbn::linux_hid {

class logitech_hidpp_device_name_resolver final {
public:
  struct paired_device_info final {
    uint8_t device_index{0};
    std::string name;
    uint8_t device_type{0xff}; // 0=keyboard, 1=remote, 2=numpad, 3=mouse, 4=touchpad, 5=trackball
  };

  static bool is_logitech_receiver(uint16_t vendor_id, uint16_t product_id) {
    if (vendor_id != 0x046d) {
      return false;
    }
    switch (product_id) {
      case 0xc548: // Logi Bolt Receiver
      case 0xc52b: // Unifying Receiver
      case 0xc52f: // Nano Receiver
      case 0xc534: // Nano Receiver
      case 0xc547: // Lightspeed Receiver
      case 0xc539: // Lightspeed Receiver
      case 0xc53f: // Lightspeed Receiver
        return true;
      default:
        return false;
    }
  }

  // Finds all hidraw devices belonging to the same USB device as `input_dev` and
  // queries HID++ 2.0 feature 0x0005 (DEVICE_NAME_TYPE) for slots 1..6.
  static std::vector<paired_device_info> query_paired_devices(struct udev* udev,
                                                              struct udev_device* input_dev) {
    std::vector<paired_device_info> results;
    if (!udev || !input_dev) {
      return results;
    }

    struct udev_device* usb_dev = udev_device_get_parent_with_subsystem_devtype(input_dev, "usb", "usb_device");
    if (!usb_dev) {
      return results;
    }

    struct udev_enumerate* en = udev_enumerate_new(udev);
    if (!en) {
      return results;
    }
    udev_enumerate_add_match_subsystem(en, "hidraw");
    udev_enumerate_add_match_parent(en, usb_dev);
    udev_enumerate_scan_devices(en);

    std::vector<std::string> hidraw_nodes;
    struct udev_list_entry* entry = nullptr;
    udev_list_entry_foreach(entry, udev_enumerate_get_list_entry(en)) {
      const char* path = udev_list_entry_get_name(entry);
      if (struct udev_device* raw = udev_device_new_from_syspath(udev, path)) {
        if (const char* node = udev_device_get_devnode(raw)) {
          hidraw_nodes.emplace_back(node);
        }
        udev_device_unref(raw);
      }
    }
    udev_enumerate_unref(en);

    // Probe hidraw interfaces of this USB receiver (HID++ vendor interface is usually input2)
    for (const auto& node : hidraw_nodes) {
      auto queried = probe_hidraw_node(node);
      if (!queried.empty()) {
        return queried;
      }
    }
    return results;
  }

  static std::optional<std::string> pick_best_name(const std::vector<paired_device_info>& devices,
                                                   bool is_keyboard,
                                                   bool is_pointing) {
    if (devices.empty()) {
      return std::nullopt;
    }
    // Prefer exact device type match
    for (const auto& d : devices) {
      bool is_mouse_type = (d.device_type == 3 || d.device_type == 4 || d.device_type == 5);
      bool is_kb_type = (d.device_type == 0 || d.device_type == 2);
      if (is_pointing && !is_keyboard && is_mouse_type && !d.name.empty()) {
        return d.name;
      }
      if (is_keyboard && !is_pointing && is_kb_type && !d.name.empty()) {
        return d.name;
      }
    }
    // Fallback to first named paired device on this receiver
    for (const auto& d : devices) {
      if (!d.name.empty()) {
        return d.name;
      }
    }
    return std::nullopt;
  }

private:
  static constexpr uint8_t kLongReportId = 0x11;
  static constexpr uint8_t kShortReportId = 0x10;
  static constexpr uint8_t kSwId = 0x0a;

  static std::optional<std::array<uint8_t, 20>> send_hidpp_long(
      int fd,
      uint8_t dev_idx,
      uint8_t feature_idx,
      uint8_t func_id,
      std::array<uint8_t, 16> params = {}) {
    std::array<uint8_t, 20> req{};
    req[0] = kLongReportId;
    req[1] = dev_idx;
    req[2] = feature_idx;
    req[3] = static_cast<uint8_t>((func_id << 4) | kSwId);
    std::memcpy(req.data() + 4, params.data(), 16);

    if (write(fd, req.data(), req.size()) != static_cast<ssize_t>(req.size())) {
      return std::nullopt;
    }

    // Wait up to 80ms for matching reply
    for (int tries = 0; tries < 4; ++tries) {
      struct pollfd pfd {.fd = fd, .events = POLLIN, .revents = 0};
      int r = poll(&pfd, 1, 25);
      if (r <= 0 || !(pfd.revents & POLLIN)) {
        break;
      }
      std::array<uint8_t, 20> resp{};
      ssize_t n = read(fd, resp.data(), resp.size());
      if (n < 7) {
        continue;
      }
      if (resp[0] != kLongReportId && resp[0] != kShortReportId) {
        continue;
      }
      if (resp[1] != dev_idx) {
        continue;
      }
      // HID++ 1.0 or 2.0 error frame
      if (resp[2] == 0x8f || resp[2] == 0xff) {
        return std::nullopt;
      }
      if (resp[2] == feature_idx && (resp[3] & 0x0f) == kSwId) {
        return resp;
      }
    }
    return std::nullopt;
  }

  static std::vector<paired_device_info> probe_hidraw_node(const std::string& node) {
    std::vector<paired_device_info> results;
    int fd = open(node.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
      return results;
    }

    // Drain any stale reports
    std::array<uint8_t, 64> drain{};
    while (read(fd, drain.data(), drain.size()) > 0) {}

    // Probe paired device indices 1..6 (and 0xff for direct connection)
    for (uint8_t idx : {uint8_t(1), uint8_t(2), uint8_t(3), uint8_t(4), uint8_t(5), uint8_t(6)}) {
      // ROOT (0x00), getFeature (0x00) for DEVICE_NAME_TYPE (0x0005)
      std::array<uint8_t, 16> p{};
      p[0] = 0x00;
      p[1] = 0x05;
      auto root_resp = send_hidpp_long(fd, idx, 0x00, 0x00, p);
      if (!root_resp) {
        continue;
      }
      uint8_t name_feat_idx = (*root_resp)[4];
      if (name_feat_idx == 0) {
        continue;
      }

      // Function 0: getDeviceNameCount -> resp[4] = length
      auto len_resp = send_hidpp_long(fd, idx, name_feat_idx, 0x00);
      if (!len_resp) {
        continue;
      }
      uint8_t name_len = (*len_resp)[4];
      if (name_len == 0 || name_len > 64) {
        continue;
      }

      // Function 1: getDeviceName(offset) -> up to 16 bytes per chunk
      std::string name;
      for (uint8_t off = 0; off < name_len; off = static_cast<uint8_t>(off + 16)) {
        std::array<uint8_t, 16> np{};
        np[0] = off;
        auto chunk = send_hidpp_long(fd, idx, name_feat_idx, 0x01, np);
        if (!chunk) {
          break;
        }
        size_t take = std::min<size_t>(16, name_len - off);
        for (size_t i = 0; i < take; ++i) {
          char c = static_cast<char>((*chunk)[4 + i]);
          if (c == '\0') {
            break;
          }
          name.push_back(c);
        }
      }

      // Function 2: getDeviceType -> resp[4] = type
      uint8_t dtype = 0xff;
      if (auto type_resp = send_hidpp_long(fd, idx, name_feat_idx, 0x02)) {
        dtype = (*type_resp)[4];
      }

      if (!name.empty()) {
        results.push_back(paired_device_info{
            .device_index = idx,
            .name = std::move(name),
            .device_type = dtype,
        });
      }
    }

    close(fd);
    return results;
  }
};

} // namespace krbn::linux_hid
