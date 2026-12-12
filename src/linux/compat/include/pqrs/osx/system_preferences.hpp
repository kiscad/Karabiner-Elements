#pragma once

// Linux compatibility implementation for pqrs::osx::system_preferences

#include <pqrs/hash.hpp>

namespace pqrs::osx::system_preferences {
class properties final {
public:
  [[nodiscard]] bool get_use_fkeys_as_standard_function_keys() const noexcept {
    return use_fkeys_as_standard_function_keys_;
  }

  void set_use_fkeys_as_standard_function_keys(bool value) noexcept {
    use_fkeys_as_standard_function_keys_ = value;
  }

  [[nodiscard]] bool get_scroll_direction_is_natural() const noexcept {
    return scroll_direction_is_natural_;
  }

  void set_scroll_direction_is_natural(bool value) noexcept {
    scroll_direction_is_natural_ = value;
  }

  void update() {
    // On Linux, function keys act as standard F1-F12 by default unless remapped.
  }

  [[nodiscard]] bool operator==(const properties& other) const noexcept = default;

private:
  bool use_fkeys_as_standard_function_keys_{true};
  bool scroll_direction_is_natural_{false};
};
} // namespace pqrs::osx::system_preferences

namespace std {
template <>
struct hash<pqrs::osx::system_preferences::properties> final {
  [[nodiscard]] std::size_t operator()(const pqrs::osx::system_preferences::properties& value) const noexcept {
    std::size_t h = 0;
    pqrs::hash::combine(h, value.get_use_fkeys_as_standard_function_keys());
    pqrs::hash::combine(h, value.get_scroll_direction_is_natural());
    return h;
  }
};
} // namespace std
