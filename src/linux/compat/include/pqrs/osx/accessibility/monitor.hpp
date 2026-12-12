#pragma once

// Linux compatibility types for pqrs::osx::accessibility::monitor::configuration

#include <functional>
#include <memory>
#include <nod/nod.hpp>
#include <optional>
#include <pqrs/dispatcher.hpp>
#include <string>

namespace pqrs::osx::accessibility {
inline bool is_process_trusted_with_prompt() { return true; }
inline bool is_process_trusted() { return true; }

class monitor final {
public:
  struct configuration final {
    bool frontmost_application{true};
    bool focused_ui_element{false};
    bool focused_window{false};

    bool operator==(const configuration&) const = default;
  };
};
} // namespace pqrs::osx::accessibility
