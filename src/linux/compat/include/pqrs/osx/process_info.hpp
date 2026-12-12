#pragma once

// Linux compatibility shim for pqrs::osx::process_info

namespace pqrs::osx::process_info {
inline void enable_sudden_termination() {}
inline void disable_sudden_termination() {}

class scoped_sudden_termination_blocker final {
public:
  scoped_sudden_termination_blocker() = default;
  ~scoped_sudden_termination_blocker() = default;
  scoped_sudden_termination_blocker(const scoped_sudden_termination_blocker&) = delete;
  scoped_sudden_termination_blocker& operator=(const scoped_sudden_termination_blocker&) = delete;
};
} // namespace pqrs::osx::process_info
