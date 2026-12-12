#pragma once

// Linux compatibility implementation for pqrs::osx::iokit_power_management::monitor

#include <chrono>
#include <cstdint>
#include <memory>
#include <nod/nod.hpp>
#include <pqrs/cf/run_loop_thread.hpp>
#include <pqrs/dispatcher.hpp>
#include <pqrs/thread_wait.hpp>
#include <string>

inline void IOAllowPowerChange(uint32_t, intptr_t) {}

namespace pqrs::osx::iokit_power_management {
class monitor final : public pqrs::dispatcher::extra::dispatcher_client {
  pqrs::dispatcher::extra::dispatcher_client_constructor_exception_guard dispatcher_client_constructor_guard_{*this};

public:
  nod::signal<void(uint32_t, intptr_t, std::shared_ptr<pqrs::thread_wait>)> system_will_sleep;
  nod::signal<void()> system_will_power_on;
  nod::signal<void()> system_has_powered_on;
  nod::signal<void(uint32_t, intptr_t, std::shared_ptr<pqrs::thread_wait>)> can_system_sleep;
  nod::signal<void()> system_will_not_sleep;
  nod::signal<void(const std::string&)> error_occurred;

  monitor(const monitor&) = delete;

  monitor(std::weak_ptr<pqrs::dispatcher::dispatcher> weak_dispatcher,
          std::shared_ptr<pqrs::cf::run_loop_thread>)
      : dispatcher_client(weak_dispatcher) {
    dispatcher_client_constructor_guard_.initialize();
  }

  ~monitor() override {
    detach_from_dispatcher();
  }

  void async_start() {}
  void async_stop() {}
  void async_allow_power_change(uint32_t) {}
};
} // namespace pqrs::osx::iokit_power_management
