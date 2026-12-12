#pragma once

// Linux compatibility implementation for pqrs::karabiner::driverkit::virtual_hid_device_service

#include "virtual_hid_device_driver.hpp"
#include <functional>
#include <nod/nod.hpp>
#include <pqrs/hid.hpp>
#include <pqrs/osx/iokit_types.hpp>
#include <system_error>

namespace pqrs::karabiner::driverkit::virtual_hid_device_service {

class virtual_hid_keyboard_parameters final {
public:
  virtual_hid_keyboard_parameters() = default;

  [[nodiscard]] pqrs::hid::vendor_id::value_t get_vendor_id() const { return vendor_id_; }
  void set_vendor_id(pqrs::hid::vendor_id::value_t v) { vendor_id_ = v; }

  [[nodiscard]] pqrs::hid::product_id::value_t get_product_id() const { return product_id_; }
  void set_product_id(pqrs::hid::product_id::value_t v) { product_id_ = v; }

  [[nodiscard]] pqrs::hid::country_code::value_t get_country_code() const { return country_code_; }
  void set_country_code(pqrs::hid::country_code::value_t v) { country_code_ = v; }

private:
  pqrs::hid::vendor_id::value_t vendor_id_{0x16c0};
  pqrs::hid::product_id::value_t product_id_{0x27db};
  pqrs::hid::country_code::value_t country_code_{0};
};

class client {
public:
  nod::signal<void()> connected;
  nod::signal<void(const std::error_code&)> connect_failed;
  nod::signal<void()> closed;
  nod::signal<void(const std::error_code&)> error_occurred;
  nod::signal<void(bool)> driver_activated;
  nod::signal<void(bool)> driver_connected;
  nod::signal<void(bool)> driver_version_mismatched;
  nod::signal<void(bool)> virtual_hid_keyboard_ready;
  nod::signal<void(bool)> virtual_hid_pointing_ready;

  virtual ~client() = default;

  virtual void async_start() {}
  virtual void async_stop() {}
  virtual void async_virtual_hid_keyboard_initialize(const virtual_hid_keyboard_parameters&) {}
  virtual void async_virtual_hid_keyboard_terminate() {}
  virtual void async_virtual_hid_keyboard_reset() {}
  virtual void async_virtual_hid_pointing_initialize() {}
  virtual void async_virtual_hid_pointing_terminate() {}
  virtual void async_virtual_hid_pointing_reset() {}

  virtual void async_post_report(const virtual_hid_device_driver::hid_report::keyboard_input&) {}
  virtual void async_post_report(const virtual_hid_device_driver::hid_report::consumer_input&) {}
  virtual void async_post_report(const virtual_hid_device_driver::hid_report::apple_vendor_top_case_input&) {}
  virtual void async_post_report(const virtual_hid_device_driver::hid_report::apple_vendor_keyboard_input&) {}
  virtual void async_post_report(const virtual_hid_device_driver::hid_report::generic_desktop_input&) {}
  virtual void async_post_report(const virtual_hid_device_driver::hid_report::pointing_input&) {}
};

} // namespace pqrs::karabiner::driverkit::virtual_hid_device_service
