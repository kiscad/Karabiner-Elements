#pragma once

// Linux compatibility implementation for pqrs::osx::iokit_types

#include <compare>
#include <cstdint>
#include <functional>
#include <iostream>
#include <string>
#include <type_safe/strong_typedef.hpp>

using CFIndex = int64_t;

namespace pqrs::osx {
namespace iokit_registry_entry_id {
struct value_t : type_safe::strong_typedef<value_t, uint64_t>,
                 type_safe::strong_typedef_op::equality_comparison<value_t>,
                 type_safe::strong_typedef_op::relational_comparison<value_t> {
  using strong_typedef::strong_typedef;

  [[nodiscard]] constexpr auto operator<=>(const value_t& other) const noexcept {
    return type_safe::get(*this) <=> type_safe::get(other);
  }
};

inline std::ostream& operator<<(std::ostream& stream, const value_t& value) {
  return stream << type_safe::get(value);
}
} // namespace iokit_registry_entry_id

namespace iokit_hid_location_id {
struct value_t : type_safe::strong_typedef<value_t, uint64_t>,
                 type_safe::strong_typedef_op::equality_comparison<value_t>,
                 type_safe::strong_typedef_op::relational_comparison<value_t> {
  using strong_typedef::strong_typedef;

  [[nodiscard]] constexpr auto operator<=>(const value_t& other) const noexcept {
    return type_safe::get(*this) <=> type_safe::get(other);
  }
};

inline std::ostream& operator<<(std::ostream& stream, const value_t& value) {
  return stream << type_safe::get(value);
}
} // namespace iokit_hid_location_id

namespace iokit_keyboard_type {
struct value_t : type_safe::strong_typedef<value_t, uint64_t>,
                 type_safe::strong_typedef_op::equality_comparison<value_t>,
                 type_safe::strong_typedef_op::relational_comparison<value_t> {
  using strong_typedef::strong_typedef;

  [[nodiscard]] constexpr auto operator<=>(const value_t& other) const noexcept {
    return type_safe::get(*this) <=> type_safe::get(other);
  }
};

inline std::ostream& operator<<(std::ostream& stream, const value_t& value) {
  return stream << type_safe::get(value);
}

constexpr value_t ansi(40);
constexpr value_t iso(41);
constexpr value_t jis(42);

[[nodiscard]] inline std::string make_string(value_t t) {
  if (t == iso) {
    return "iso";
  } else if (t == jis) {
    return "jis";
  }
  return "ansi";
}
} // namespace iokit_keyboard_type
} // namespace pqrs::osx

namespace std {
template <>
struct hash<pqrs::osx::iokit_registry_entry_id::value_t> : type_safe::hashable<pqrs::osx::iokit_registry_entry_id::value_t> {
};

template <>
struct hash<pqrs::osx::iokit_hid_location_id::value_t> : type_safe::hashable<pqrs::osx::iokit_hid_location_id::value_t> {
};

template <>
struct hash<pqrs::osx::iokit_keyboard_type::value_t> : type_safe::hashable<pqrs::osx::iokit_keyboard_type::value_t> {
};
} // namespace std
