#pragma once

// Linux compatibility shim for pqrs::osx::autorelease_pool

#include <functional>

namespace pqrs::osx::autorelease_pool {
inline void execute_with_autorelease_pool(const std::function<void()>& f) {
  if (f) {
    f();
  }
}
} // namespace pqrs::osx::autorelease_pool
