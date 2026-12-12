#pragma once

// Linux compatibility implementation for pqrs::karabiner::driverkit::virtual_hid_device_driver

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>

namespace pqrs::karabiner::driverkit::virtual_hid_device_driver::hid_report {

enum class modifier : uint8_t {
  left_control = 0x1 << 0,
  left_shift = 0x1 << 1,
  left_option = 0x1 << 2,
  left_command = 0x1 << 3,
  right_control = 0x1 << 4,
  right_shift = 0x1 << 5,
  right_option = 0x1 << 6,
  right_command = 0x1 << 7,
};

class modifiers final {
public:
  modifiers() : modifiers_(0) {}

  uint8_t get_raw_value() const {
    return modifiers_;
  }

  bool empty() const {
    return modifiers_ == 0;
  }

  void clear() {
    modifiers_ = 0;
  }

  void insert(modifier value) {
    modifiers_ |= static_cast<uint8_t>(value);
  }

  void erase(modifier value) {
    modifiers_ &= ~static_cast<uint8_t>(value);
  }

  bool exists(modifier value) const {
    return (modifiers_ & static_cast<uint8_t>(value)) != 0;
  }

  bool operator==(const modifiers& other) const = default;

private:
  uint8_t modifiers_;
};

class keys final {
public:
  keys() {
    clear();
  }

  const std::array<uint16_t, 32>& get_raw_value() const {
    return keys_;
  }

  bool empty() const {
    for (const auto& k : keys_) {
      if (k != 0) {
        return false;
      }
    }
    return true;
  }

  void clear() {
    keys_.fill(0);
  }

  void insert(uint16_t key) {
    if (key == 0 || exists(key)) {
      return;
    }
    for (auto& k : keys_) {
      if (k == 0) {
        k = key;
        return;
      }
    }
  }

  void erase(uint16_t key) {
    for (auto& k : keys_) {
      if (k == key) {
        k = 0;
      }
    }
  }

  bool exists(uint16_t key) const {
    if (key == 0) {
      return false;
    }
    for (const auto& k : keys_) {
      if (k == key) {
        return true;
      }
    }
    return false;
  }

  size_t count() const {
    size_t c = 0;
    for (const auto& k : keys_) {
      if (k != 0) {
        ++c;
      }
    }
    return c;
  }

  bool operator==(const keys& other) const = default;

private:
  std::array<uint16_t, 32> keys_;
};

class buttons final {
public:
  buttons() : buttons_(0) {}

  uint32_t get_raw_value() const {
    return buttons_;
  }

  bool empty() const {
    return buttons_ == 0;
  }

  void clear() {
    buttons_ = 0;
  }

  void insert(uint8_t button) {
    if (button >= 1 && button <= 32) {
      buttons_ |= (uint32_t(1) << (button - 1));
    }
  }

  void erase(uint8_t button) {
    if (button >= 1 && button <= 32) {
      buttons_ &= ~(uint32_t(1) << (button - 1));
    }
  }

  bool exists(uint8_t button) const {
    if (button >= 1 && button <= 32) {
      return (buttons_ & (uint32_t(1) << (button - 1))) != 0;
    }
    return false;
  }

  bool operator==(const buttons& other) const = default;

private:
  uint32_t buttons_;
};

struct keyboard_input final {
  uint8_t report_id = 1;
  hid_report::modifiers modifiers;
  uint8_t reserved = 0;
  hid_report::keys keys;

  bool operator==(const keyboard_input& other) const = default;
};

struct consumer_input final {
  uint8_t report_id = 2;
  hid_report::keys keys;

  bool operator==(const consumer_input& other) const = default;
};

struct apple_vendor_keyboard_input final {
  uint8_t report_id = 3;
  hid_report::keys keys;

  bool operator==(const apple_vendor_keyboard_input& other) const = default;
};

struct apple_vendor_top_case_input final {
  uint8_t report_id = 4;
  hid_report::keys keys;

  bool operator==(const apple_vendor_top_case_input& other) const = default;
};

struct generic_desktop_input final {
  uint8_t report_id = 5;
  hid_report::keys keys;

  bool operator==(const generic_desktop_input& other) const = default;
};

struct pointing_input final {
  uint8_t report_id = 1;
  hid_report::buttons buttons;
  int8_t x = 0;
  int8_t y = 0;
  int8_t vertical_wheel = 0;
  int8_t horizontal_wheel = 0;

  bool operator==(const pointing_input& other) const = default;
};

} // namespace pqrs::karabiner::driverkit::virtual_hid_device_driver::hid_report
