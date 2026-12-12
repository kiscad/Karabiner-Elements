#pragma once

// Linux compatibility implementation for pqrs::osx::chrono

#include <chrono>
#include <cstdint>
#include <ostream>
#include <time.h>
#include <type_safe/strong_typedef.hpp>

namespace pqrs::osx::chrono {
struct absolute_time_duration : type_safe::strong_typedef<absolute_time_duration, int64_t>,
                                type_safe::strong_typedef_op::equality_comparison<absolute_time_duration>,
                                type_safe::strong_typedef_op::relational_comparison<absolute_time_duration>,
                                type_safe::strong_typedef_op::unary_plus<absolute_time_duration>,
                                type_safe::strong_typedef_op::unary_minus<absolute_time_duration>,
                                type_safe::strong_typedef_op::addition<absolute_time_duration>,
                                type_safe::strong_typedef_op::subtraction<absolute_time_duration>,
                                type_safe::strong_typedef_op::increment<absolute_time_duration>,
                                type_safe::strong_typedef_op::decrement<absolute_time_duration> {
  using strong_typedef::strong_typedef;
};

inline std::ostream& operator<<(std::ostream& stream, const absolute_time_duration& value) {
  return stream << type_safe::get(value);
}

struct absolute_time_point : type_safe::strong_typedef<absolute_time_point, uint64_t>,
                             type_safe::strong_typedef_op::equality_comparison<absolute_time_point>,
                             type_safe::strong_typedef_op::relational_comparison<absolute_time_point>,
                             type_safe::strong_typedef_op::increment<absolute_time_point>,
                             type_safe::strong_typedef_op::decrement<absolute_time_point> {
  using strong_typedef::strong_typedef;
};

[[nodiscard]] inline absolute_time_duration operator-(const absolute_time_point& a,
                                                      const absolute_time_point& b) noexcept {
  return absolute_time_duration(static_cast<int64_t>(type_safe::get(a) - type_safe::get(b)));
}

[[nodiscard]] inline absolute_time_point operator+(const absolute_time_point& a,
                                                   const absolute_time_duration& b) noexcept {
  return absolute_time_point(static_cast<uint64_t>(static_cast<int64_t>(type_safe::get(a)) + type_safe::get(b)));
}

[[nodiscard]] inline absolute_time_point operator-(const absolute_time_point& a,
                                                   const absolute_time_duration& b) noexcept {
  return absolute_time_point(static_cast<uint64_t>(static_cast<int64_t>(type_safe::get(a)) - type_safe::get(b)));
}

inline absolute_time_point& operator+=(absolute_time_point& a,
                                       const absolute_time_duration& b) noexcept {
  a = a + b;
  return a;
}

inline absolute_time_point& operator-=(absolute_time_point& a,
                                       const absolute_time_duration& b) noexcept {
  a = a - b;
  return a;
}

inline std::ostream& operator<<(std::ostream& stream, const absolute_time_point& value) {
  return stream << type_safe::get(value);
}

[[nodiscard]] inline absolute_time_point mach_absolute_time_point() noexcept {
  timespec ts{};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return absolute_time_point(
      static_cast<uint64_t>(ts.tv_sec) * 1000000000ULL +
      static_cast<uint64_t>(ts.tv_nsec));
}

[[nodiscard]] inline std::chrono::nanoseconds make_nanoseconds(absolute_time_duration time) noexcept {
  return std::chrono::nanoseconds(type_safe::get(time));
}

[[nodiscard]] inline std::chrono::milliseconds make_milliseconds(absolute_time_duration time) noexcept {
  return std::chrono::duration_cast<std::chrono::milliseconds>(make_nanoseconds(time));
}

[[nodiscard]] inline absolute_time_duration make_absolute_time_duration(std::chrono::nanoseconds time) noexcept {
  return absolute_time_duration(time.count());
}
} // namespace pqrs::osx::chrono

namespace std {
template <>
struct hash<pqrs::osx::chrono::absolute_time_duration> : type_safe::hashable<pqrs::osx::chrono::absolute_time_duration> {
};

template <>
struct hash<pqrs::osx::chrono::absolute_time_point> : type_safe::hashable<pqrs::osx::chrono::absolute_time_point> {
};
} // namespace std
