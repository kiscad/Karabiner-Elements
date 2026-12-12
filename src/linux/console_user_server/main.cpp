// Linux Karabiner-Console-User-Server:
// Per-user background daemon that monitors ~/.config/karabiner/karabiner.json,
// connects to karabiner-core-service daemon, executes shell_command / send_user_command /
// select_input_source / software_function, and serves Settings / EventViewer / Tray clients.

#include "console_user_server/send_user_command_handler.hpp"
#include "console_user_server/shell_command_handler.hpp"
#include "constants.hpp"
#include "core_service_daemon_client.hpp"
#include "dispatcher_utility.hpp"
#include "filesystem_utility.hpp"
#include "karabiner_version.h"
#include "linux/desktop/desktop_backend.hpp"
#include "linux/desktop/linux_software_function_handler.hpp"
#include "logger.hpp"
#include "monitor/configuration_monitor.hpp"
#include "types.hpp"
#include <atomic>
#include <chrono>
#include <csignal>
#include <memory>
#include <pqrs/dispatcher.hpp>
#include <pqrs/osx/xpc.hpp>
#include <thread>
#include <unistd.h>

namespace {

std::atomic<bool> g_terminate{false};

void signal_handler(int) {
  g_terminate.store(true);
}

namespace xpc = pqrs::osx::xpc;

class console_user_server_app final : public pqrs::dispatcher::extra::dispatcher_client {
  pqrs::dispatcher::extra::dispatcher_client_constructor_exception_guard dispatcher_client_constructor_guard_{*this};

public:
  console_user_server_app()
      : shell_command_handler_(std::make_unique<krbn::console_user_server::shell_command_handler>()),
        send_user_command_handler_(std::make_unique<krbn::console_user_server::send_user_command_handler>()),
        software_function_handler_(std::make_shared<krbn::linux_desktop::software_function_handler>()),
        desktop_backend_(krbn::linux_desktop::create_desktop_backend()) {
    dispatcher_client_constructor_guard_.initialize([&] {
      // Ensure user directories exist
      krbn::filesystem_utility::create_directories(krbn::constants::get_user_configuration_directory());
      krbn::filesystem_utility::create_directories(krbn::constants::get_user_complex_modifications_assets_directory());
      krbn::filesystem_utility::create_directories(krbn::constants::get_user_core_configuration_automatic_backups_directory());
      krbn::filesystem_utility::create_directories(krbn::constants::get_user_log_directory());
      krbn::filesystem_utility::create_directories(krbn::constants::get_user_tmp_directory());

      // Start Unix socket server for Settings / EventViewer / Tray
      server_ = std::make_shared<xpc::listener>(
          weak_dispatcher_,
          xpc::listener_options{
              .common_parameters = {
                  .max_message_size = krbn::constants::xpc_max_message_size,
              },
              .listener_parameters = {
                  .service_name = krbn::constants::get_console_user_server_mach_service_name(),
              },
          });

      server_->request_received.connect([this](const auto& ctx, auto&& buffer) {
        handle_client_request(ctx, buffer);
      });
      server_->async_start();

      // Connect to privileged core_service daemon
      daemon_client_ = std::make_shared<krbn::core_service_daemon_client>();
      daemon_client_->connected.connect([this] {
        krbn::logger::get_logger()->info("Connected to karabiner-core-service daemon");
        daemon_client_->async_console_user_id_changed(true);
        daemon_client_->async_start_device_grabber(
            krbn::constants::get_user_core_configuration_file_path().string());
      });

      daemon_client_->received.connect([this](krbn::operation_type op, const nlohmann::json& j) {
        handle_daemon_message(op, j);
      });

      daemon_client_->async_start();
    });
  }

  ~console_user_server_app() override {
    detach_from_dispatcher([this] {
      if (daemon_client_) {
        daemon_client_->unregister_callbacks_and_detach();
        daemon_client_ = nullptr;
      }
      server_ = nullptr;
      shell_command_handler_ = nullptr;
      send_user_command_handler_ = nullptr;
      software_function_handler_ = nullptr;
    });
  }

private:
  void handle_daemon_message(krbn::operation_type op, const nlohmann::json& j) {
    try {
      switch (op) {
        case krbn::operation_type::shell_command_execution:
          if (j.contains("shell_command")) {
            shell_command_handler_->run(j.at("shell_command").get<std::string>());
          }
          break;

        case krbn::operation_type::send_user_command:
          if (j.contains("user_command")) {
            send_user_command_handler_->run(j.at("user_command"));
          }
          break;

        case krbn::operation_type::select_input_source:
          if (j.contains("input_source_specifiers") && desktop_backend_) {
            auto specs = j.at("input_source_specifiers")
                             .get<std::vector<pqrs::osx::input_source_selector::specifier>>();
            desktop_backend_->select_input_source(specs);
          }
          break;

        case krbn::operation_type::software_function:
          if (j.contains("software_function")) {
            software_function_handler_->execute_software_function(
                j.at("software_function").get<krbn::software_function>());
          }
          break;

        case krbn::operation_type::frontmost_application_changed:
          if (j.contains("frontmost_application")) {
            software_function_handler_->add_frontmost_application_history(
                j.at("frontmost_application").get<krbn::application>());
          }
          break;

        case krbn::operation_type::focused_ui_element_changed:
          if (j.contains("focused_ui_element")) {
            software_function_handler_->set_focused_ui_element(
                j.at("focused_ui_element").get<krbn::focused_ui_element>());
          }
          break;

        default:
          break;
      }
    } catch (const std::exception& e) {
      krbn::logger::get_logger()->error("handle_daemon_message error: {0}", e.what());
    }
  }

  void handle_client_request(const xpc::request_context& ctx,
                             const std::shared_ptr<const std::vector<uint8_t>>& buffer) {
    if (!buffer || buffer->empty()) {
      reply_json(ctx.reply, {{"operation_type", krbn::operation_type::none}});
      return;
    }

    try {
      auto j = nlohmann::json::from_msgpack(*buffer);
      auto op = j.at("operation_type").get<krbn::operation_type>();

      switch (op) {
        case krbn::operation_type::get_frontmost_application_history: {
          auto reply = ctx.reply;
          software_function_handler_->async_invoke_with_frontmost_application_history(
              [this, reply](const auto& history) {
                reply_json(reply, {
                                      {"operation_type", krbn::operation_type::frontmost_application_history},
                                      {"frontmost_application_history", history},
                                  });
              });
          break;
        }

        case krbn::operation_type::get_settings_window_guidance:
          reply_json(ctx.reply, {
                                    {"operation_type", krbn::operation_type::settings_window_guidance},
                                    {"settings_window_guidance", krbn::settings_window_guidance_state()},
                                });
          break;

        default:
          reply_json(ctx.reply, {{"operation_type", krbn::operation_type::none}});
          break;
      }
    } catch (const std::exception& e) {
      krbn::logger::get_logger()->error("console_user_server request error: {0}", e.what());
      reply_json(ctx.reply, {{"operation_type", krbn::operation_type::none}});
    }
  }

  void reply_json(xpc::reply_token token, const nlohmann::json& j) {
    if (server_) {
      server_->async_reply(token, std::make_shared<const std::vector<uint8_t>>(nlohmann::json::to_msgpack(j)));
    }
  }

  std::unique_ptr<krbn::console_user_server::shell_command_handler> shell_command_handler_;
  std::unique_ptr<krbn::console_user_server::send_user_command_handler> send_user_command_handler_;
  std::shared_ptr<krbn::linux_desktop::software_function_handler> software_function_handler_;
  std::unique_ptr<krbn::linux_desktop::desktop_backend> desktop_backend_;
  std::shared_ptr<xpc::listener> server_;
  std::shared_ptr<krbn::core_service_daemon_client> daemon_client_;
};

} // namespace

int main() {
  signal(SIGINT, signal_handler);
  signal(SIGTERM, signal_handler);
  signal(SIGPIPE, SIG_IGN);

  auto scoped_dispatcher_manager = krbn::dispatcher_utility::initialize_dispatchers();

  if (!krbn::constants::get_user_log_directory().empty()) {
    krbn::logger::set_async_rotating_logger(
        "console_user_server",
        krbn::constants::get_user_log_directory() / "console_user_server.log",
        krbn::filesystem_utility::permissions_0700);
  }

  krbn::logger::get_logger()->info("karabiner-console-user-server version {0} starting...", karabiner_version);

  console_user_server_app app;
  while (!g_terminate.load()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
  }

  krbn::logger::get_logger()->info("karabiner-console-user-server shutting down.");
  return 0;
}
