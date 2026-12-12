#pragma once

// Linux compatibility implementation for pqrs::osx::session::monitor
// Monitors active console session on Linux (always active for current graphical user or via loginctl).

#include <chrono>
#include <cstdlib>
#include <nod/nod.hpp>
#include <optional>
#include <pqrs/dispatcher.hpp>
#include <unistd.h>

namespace pqrs::osx::session {
class monitor final : public pqrs::dispatcher::extra::dispatcher_client {
  pqrs::dispatcher::extra::dispatcher_client_constructor_exception_guard dispatcher_client_constructor_guard_{*this};

public:
  nod::signal<void(bool)> on_console_changed;

  monitor(const monitor&) = delete;

  explicit monitor(std::weak_ptr<pqrs::dispatcher::dispatcher> weak_dispatcher)
      : dispatcher_client(weak_dispatcher) {
    dispatcher_client_constructor_guard_.initialize();
  }

  ~monitor() override {
    detach_from_dispatcher([this] {
      timer_.stop();
    });
  }

  void async_start(std::chrono::milliseconds check_interval) {
    enqueue_to_dispatcher([this, check_interval] {
      check_session();
      timer_.start(
          [this] {
            check_session();
          },
          check_interval);
    });
  }

  void async_stop() {
    enqueue_to_dispatcher([this] {
      timer_.stop();
    });
  }

private:
  void check_session() {
    bool active = true;
    if (!last_on_console_ || *last_on_console_ != active) {
      last_on_console_ = active;
      on_console_changed(active);
    }
  }

  pqrs::dispatcher::extra::timer timer_{*this};
  std::optional<bool> last_on_console_;
};
} // namespace pqrs::osx::session
