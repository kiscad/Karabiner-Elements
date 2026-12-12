#pragma once

// Linux implementation of software_function_handler (open_application, sleep_system, double_click, set_mouse_cursor_position).

#include "desktop_backend.hpp"
#include "logger.hpp"
#include "types/application.hpp"
#include "types/focused_ui_element.hpp"
#include "types/software_function.hpp"
#include <cstdlib>
#include <deque>
#include <functional>
#include <memory>
#include <pqrs/dispatcher.hpp>
#include <regex>

namespace krbn::linux_desktop {

class software_function_handler final : public pqrs::dispatcher::extra::dispatcher_client {
  pqrs::dispatcher::extra::dispatcher_client_constructor_exception_guard dispatcher_client_constructor_guard_{*this};

public:
  software_function_handler()
      : backend_(create_desktop_backend()) {
    dispatcher_client_constructor_guard_.initialize();
  }

  ~software_function_handler() override {
    detach_from_dispatcher();
  }

  void execute_software_function(const software_function& sf) {
    if (auto v = sf.get_if<software_function_details::cg_event_double_click>()) {
      execute_double_click(*v);
    } else if (auto v = sf.get_if<software_function_details::iokit_power_management_sleep_system>()) {
      execute_sleep_system(*v);
    } else if (auto v = sf.get_if<software_function_details::open_application>()) {
      execute_open_application(*v);
    } else if (auto v = sf.get_if<software_function_details::set_mouse_cursor_position>()) {
      execute_set_mouse_cursor_position(*v);
    }
  }

  void add_frontmost_application_history(const application& app) {
    std::erase_if(frontmost_application_history_,
                  [&app](const auto& h) {
                    return h.get_bundle_identifier() == app.get_bundle_identifier() &&
                           h.get_file_path() == app.get_file_path();
                  });

    frontmost_application_history_.push_front(app);
    while (frontmost_application_history_.size() > 100) {
      frontmost_application_history_.pop_back();
    }
  }

  void async_invoke_with_frontmost_application_history(
      std::function<void(const std::deque<application>&)> fn) const {
    enqueue_to_dispatcher([this, fn = std::move(fn)] {
      fn(frontmost_application_history_);
    });
  }

  void set_focused_ui_element(const focused_ui_element& el) {
    focused_ui_element_ = el;
  }

private:
  void execute_double_click(const software_function_details::cg_event_double_click& dc) {
    uint32_t btn = dc.get_button() + 1;
    static_cast<void>(system(("xdotool click --repeat 2 " + std::to_string(btn) + " >/dev/null 2>&1 &").c_str()));
  }

  void execute_sleep_system(const software_function_details::iokit_power_management_sleep_system& sleep_fn) {
    auto delay = sleep_fn.get_delay_milliseconds();
    enqueue_to_dispatcher(
        [] {
          if (system("gdbus call --system --dest org.freedesktop.login1 "
                     "--object-path /org/freedesktop/login1 "
                     "--method org.freedesktop.login1.Manager.Suspend true >/dev/null 2>&1") != 0) {
            static_cast<void>(system("systemctl suspend >/dev/null 2>&1 &"));
          }
        },
        when_now() + delay);
  }

  void execute_open_application(const software_function_details::open_application& open_app) {
    if (auto id = open_app.get_bundle_identifier()) {
      // Try gtk-launch for .desktop AppID, then direct binary fallback
      std::string cmd = "(gtk-launch '" + *id + "' || nohup '" + *id + "') >/dev/null 2>&1 &";
      static_cast<void>(system(cmd.c_str()));
    } else if (auto path = open_app.get_file_path()) {
      std::string cmd = "nohup '" + *path + "' >/dev/null 2>&1 &";
      static_cast<void>(system(cmd.c_str()));
    } else if (auto idx = open_app.get_frontmost_application_history_index()) {
      size_t remaining = *idx;
      for (const auto& h : frontmost_application_history_) {
        if (!h.get_pid() || *h.get_pid() <= 0) {
          continue;
        }
        if (remaining > 0) {
          --remaining;
          continue;
        }
        if (backend_) {
          backend_->activate_window_by_pid(*h.get_pid());
        }
        break;
      }
    }
  }

  void execute_set_mouse_cursor_position(const software_function_details::set_mouse_cursor_position& pos) {
    if (!backend_) {
      return;
    }
    CGRect bounds{{0, 0}, {1920, 1080}};
    if (pos.get_relative_to() == software_function_details::set_mouse_cursor_position::relative_to::focused_window) {
      if (auto w = backend_->get_active_window()) {
        bounds.origin.x = w->x;
        bounds.origin.y = w->y;
        bounds.size.width = w->width;
        bounds.size.height = w->height;
      }
    }
    auto pt = pos.get_point(bounds);
    backend_->move_cursor(static_cast<int>(bounds.origin.x + pt.x),
                          static_cast<int>(bounds.origin.y + pt.y));
  }

  std::unique_ptr<desktop_backend> backend_;
  std::deque<application> frontmost_application_history_;
  focused_ui_element focused_ui_element_;
};

} // namespace krbn::linux_desktop
