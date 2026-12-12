#pragma once

// Linux compatibility shim for pqrs::cf::run_loop_thread

#include <functional>
#include <memory>

namespace pqrs::cf {
class run_loop_thread final {
public:
  enum class failure_policy {
    exit,
    abort,
    throw_exception,
  };

  using execution_wrapper = std::function<void(const std::function<void()>&)>;

  run_loop_thread(failure_policy = failure_policy::exit,
                  execution_wrapper = {}) {}

  void terminate() {}

  void enqueue(std::function<void()> f) {
    if (f) {
      f();
    }
  }

  class extra final {
  public:
    static void initialize_shared_run_loop_thread(failure_policy = failure_policy::exit,
                                                  execution_wrapper = {}) {}
    static void terminate_shared_run_loop_thread() {}
    static std::shared_ptr<run_loop_thread> get_shared_run_loop_thread() {
      static auto instance = std::make_shared<run_loop_thread>();
      return instance;
    }
  };
};
} // namespace pqrs::cf
