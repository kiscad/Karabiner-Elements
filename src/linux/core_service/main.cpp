// Linux Karabiner-Core-Service entry point:
// - When run as root (euid == 0): runs privileged daemon (evdev grabber + uinput virtual HID + Unix socket server).
// - When run as normal user (or --agent): runs user desktop agent (frontmost app / input source monitor).

#include "console_user_server_peer.hpp"
#include "constants.hpp"
#include "core_service/daemon/core_service_daemon_state_manager.hpp"
#include "core_service_daemon_client.hpp"
#include "dispatcher_utility.hpp"
#include "filesystem_utility.hpp"
#include "karabiner_version.h"
#include "linux/core_service/linux_device_grabber.hpp"
#include "linux/desktop/desktop_backend.hpp"
#include "logger.hpp"
#include "types.hpp"
#include <atomic>
#include <chrono>
#include <csignal>
#include <iostream>
#include <memory>
#include <pqrs/dispatcher.hpp>
#include <pqrs/osx/xpc.hpp>
#include <string>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>

namespace {

std::atomic<bool> g_terminate{false};

void signal_handler(int) {
  g_terminate.store(true);
}

namespace xpc = pqrs::osx::xpc;

class daemon_server final : public pqrs::dispatcher::extra::dispatcher_client {
  pqrs::dispatcher::extra::dispatcher_client_constructor_exception_guard dispatcher_client_constructor_guard_{*this};

public:
  daemon_server()
      : state_manager_(std::make_shared<krbn::core_service::daemon::core_service_daemon_state_manager>()) {
    dispatcher_client_constructor_guard_.initialize([&] {
      server_ = std::make_shared<xpc::listener>(
          weak_dispatcher_,
          xpc::listener_options{
              .common_parameters = {
                  .max_message_size = krbn::constants::xpc_max_message_size,
              },
              .listener_parameters = {
                  .service_name = krbn::constants::get_core_service_daemon_mach_service_name(),
              },
          });

      server_->listener_started.connect([] {
        krbn::logger::get_logger()->info("karabiner-core-service daemon listener started");
      });

      server_->peer_invalidated.connect([this](const auto& ctx, const auto&) {
        handle_peer_closed(ctx.id);
      });

      server_->request_received.connect([this](const auto& ctx, auto&& buffer) {
        handle_request(ctx, buffer);
      });

      server_->async_start();

      // Start grabber immediately with system default config if available
      start_grabber(std::nullopt, 0);
    });
  }

  ~daemon_server() override {
    detach_from_dispatcher([this] {
      grabber_ = nullptr;
      console_user_server_peer_ = nullptr;
      server_ = nullptr;
    });
  }

private:
  void start_grabber(const std::optional<std::string>& user_config_path, uid_t uid) {
    grabber_ = nullptr;
    grabber_ = std::make_unique<krbn::linux_core_service::linux_device_grabber>(
        console_user_server_peer_, state_manager_);

    grabber_->connected_devices_changed.connect([this] {
      broadcast_connected_devices();
    });

    grabber_->notification_message_changed.connect([this](const std::string& msg) {
      broadcast_notification_message(msg);
    });

    grabber_->async_start(user_config_path, uid);
  }

  void async_respond(xpc::reply_token reply, const nlohmann::json& j) {
    if (server_) {
      server_->async_reply(reply, std::make_shared<const std::vector<uint8_t>>(nlohmann::json::to_msgpack(j)));
    }
  }

  void async_respond_none(xpc::reply_token reply) {
    async_respond(reply, nlohmann::json{{"operation_type", krbn::operation_type::none}});
  }

  void async_push(xpc::peer_id peer, const nlohmann::json& j) {
    if (server_) {
      server_->async_request(xpc::listener::async_request_parameters{
          .id = peer,
          .data = std::make_shared<const std::vector<uint8_t>>(nlohmann::json::to_msgpack(j)),
          .completion = [](auto) {},
      });
    }
  }

  void broadcast_connected_devices() {
    if (!grabber_) return;
    nlohmann::json j{
        {"operation_type", krbn::operation_type::connected_devices},
        {"connected_devices", grabber_->make_connected_devices()},
    };
    for (auto peer : connected_devices_observers_) {
      async_push(peer, j);
    }
  }

  void broadcast_notification_message(const std::string& msg) {
    nlohmann::json j{
        {"operation_type", krbn::operation_type::notification_message},
        {"notification_message", msg},
    };
    for (auto peer : notification_message_observers_) {
      async_push(peer, j);
    }
  }

  void handle_peer_closed(xpc::peer_id peer) {
    connected_devices_observers_.erase(peer);
    notification_message_observers_.erase(peer);
    if (temporarily_ignored_by_peer_.erase(peer) > 0 && grabber_) {
      std::unordered_set<krbn::device_id> merged;
      for (const auto& [p, ids] : temporarily_ignored_by_peer_) {
        merged.insert(ids.begin(), ids.end());
      }
      grabber_->async_set_temporarily_ignored_device_ids(std::move(merged));
    }
    if (console_user_server_peer_id_ == peer) {
      console_user_server_peer_id_ = std::nullopt;
      console_user_server_peer_ = nullptr;
    }
  }

  void handle_request(const xpc::request_context& ctx,
                      const std::shared_ptr<const std::vector<uint8_t>>& buffer) {
    if (!buffer || buffer->empty()) {
      async_respond_none(ctx.reply);
      return;
    }

    uid_t peer_euid = ctx.peer.identity ? ctx.peer.identity->get_euid() : 0;

    try {
      auto j = nlohmann::json::from_msgpack(*buffer);
      auto op = j.at("operation_type").get<krbn::operation_type>();

      switch (op) {
        case krbn::operation_type::console_user_id_changed:
          async_respond_none(ctx.reply);
          break;

        case krbn::operation_type::start_device_grabber: {
          console_user_server_peer_id_ = ctx.peer.id;
          console_user_server_peer_ = std::make_shared<krbn::console_user_server_peer>(
              weak_dispatcher_, server_, ctx.peer.id);
          std::optional<std::string> config_path;
          if (j.contains("user_core_configuration_file_path") && j["user_core_configuration_file_path"].is_string()) {
            config_path = j["user_core_configuration_file_path"].get<std::string>();
          }
          start_grabber(config_path, peer_euid);
          async_respond_none(ctx.reply);
          break;
        }

        case krbn::operation_type::frontmost_application_changed:
          if (grabber_ && j.contains("frontmost_application")) {
            auto app = j.at("frontmost_application").get<krbn::application>();
            grabber_->async_set_frontmost_application(app);
            if (console_user_server_peer_) {
              console_user_server_peer_->async_frontmost_application_changed(app);
            }
          }
          async_respond_none(ctx.reply);
          break;

        case krbn::operation_type::focused_ui_element_changed:
          if (grabber_ && j.contains("focused_ui_element")) {
            auto el = j.at("focused_ui_element").get<krbn::focused_ui_element>();
            grabber_->async_set_focused_ui_element(el);
            if (console_user_server_peer_) {
              console_user_server_peer_->async_focused_ui_element_changed(el);
            }
          }
          async_respond_none(ctx.reply);
          break;

        case krbn::operation_type::input_source_changed:
          if (grabber_ && j.contains("input_source_properties")) {
            grabber_->async_set_input_source(
                j.at("input_source_properties").get<pqrs::osx::input_source::properties>());
          }
          async_respond_none(ctx.reply);
          break;

        case krbn::operation_type::system_preferences_updated:
          if (grabber_ && j.contains("system_preferences_properties")) {
            grabber_->async_set_system_preferences(
                j.at("system_preferences_properties").get<pqrs::osx::system_preferences::properties>());
          }
          async_respond_none(ctx.reply);
          break;

        case krbn::operation_type::set_variables:
          if (grabber_ && j.contains("variables") && j["variables"].is_object()) {
            for (const auto& [k, v] : j["variables"].items()) {
              krbn::manipulator_environment_variable_set_variable var(
                  krbn::manipulator_environment_variable_set_variable::initialization_parameters{
                      .name = k,
                      .value = v.get<krbn::manipulator_environment_variable_value>(),
                  });
              grabber_->async_set_variable(var);
            }
          }
          async_respond_none(ctx.reply);
          break;

        case krbn::operation_type::clear_user_variables:
          if (grabber_) {
            grabber_->async_clear_user_variables();
          }
          async_respond_none(ctx.reply);
          break;

        case krbn::operation_type::observe_connected_devices:
          connected_devices_observers_.insert(ctx.peer.id);
          async_respond(ctx.reply, nlohmann::json{
                                       {"operation_type", krbn::operation_type::connected_devices},
                                       {"connected_devices", grabber_ ? nlohmann::json(grabber_->make_connected_devices()) : nlohmann::json::array()},
                                   });
          break;

        case krbn::operation_type::observe_notification_message:
          notification_message_observers_.insert(ctx.peer.id);
          async_respond(ctx.reply, nlohmann::json{
                                       {"operation_type", krbn::operation_type::notification_message},
                                       {"notification_message", grabber_ ? grabber_->get_notification_message() : ""},
                                   });
          break;

        case krbn::operation_type::get_manipulator_environment:
          async_respond(ctx.reply, nlohmann::json{
                                       {"operation_type", krbn::operation_type::manipulator_environment},
                                       {"manipulator_environment", grabber_ ? grabber_->get_manipulator_environment_json() : nlohmann::json::object()},
                                   });
          break;

        case krbn::operation_type::get_system_variables:
        case krbn::operation_type::get_multitouch_extension_variables: {
          auto env = grabber_ ? grabber_->get_manipulator_environment_json() : nlohmann::json::object();
          nlohmann::json vars = nlohmann::json::object();
          std::string prefix = (op == krbn::operation_type::get_system_variables) ? "system." : "multitouch_extension_";
          if (env.contains("variables") && env["variables"].is_object()) {
            for (const auto& [k, v] : env["variables"].items()) {
              if (k.starts_with(prefix)) {
                vars[k] = v;
              }
            }
          }
          auto resp_op = (op == krbn::operation_type::get_system_variables)
                             ? krbn::operation_type::system_variables
                             : krbn::operation_type::multitouch_extension_variables;
          auto resp_key = (op == krbn::operation_type::get_system_variables)
                              ? "system_variables"
                              : "multitouch_extension_variables";
          async_respond(ctx.reply, nlohmann::json{
                                       {"operation_type", resp_op},
                                       {resp_key, vars},
                                   });
          break;
        }

        case krbn::operation_type::temporarily_ignore_device:
          if (grabber_ && j.contains("device_id") && j.contains("ignore")) {
            auto id = j.at("device_id").get<krbn::device_id>();
            if (j.at("ignore").get<bool>()) {
              temporarily_ignored_by_peer_[ctx.peer.id].insert(id);
            } else {
              temporarily_ignored_by_peer_[ctx.peer.id].erase(id);
            }
            std::unordered_set<krbn::device_id> merged;
            for (const auto& [p, ids] : temporarily_ignored_by_peer_) {
              merged.insert(ids.begin(), ids.end());
            }
            grabber_->async_set_temporarily_ignored_device_ids(std::move(merged));
          }
          async_respond_none(ctx.reply);
          break;

        default:
          async_respond_none(ctx.reply);
          break;
      }
    } catch (const std::exception& e) {
      krbn::logger::get_logger()->error("daemon_server request error: {0}", e.what());
      async_respond_none(ctx.reply);
    }
  }

  std::shared_ptr<krbn::core_service::daemon::core_service_daemon_state_manager> state_manager_;
  std::shared_ptr<xpc::listener> server_;
  std::optional<xpc::peer_id> console_user_server_peer_id_;
  std::shared_ptr<krbn::console_user_server_peer> console_user_server_peer_;
  std::unique_ptr<krbn::linux_core_service::linux_device_grabber> grabber_;
  std::unordered_set<xpc::peer_id> connected_devices_observers_;
  std::unordered_set<xpc::peer_id> notification_message_observers_;
  std::unordered_map<xpc::peer_id, std::unordered_set<krbn::device_id>> temporarily_ignored_by_peer_;
};

int run_daemon() {
  krbn::filesystem_utility::create_directories("/var/log/karabiner");
  krbn::filesystem_utility::create_directories(krbn::constants::get_tmp_directory());
  krbn::logger::set_async_rotating_logger(
      "core_service_daemon",
      "/var/log/karabiner/core_service_daemon.log",
      krbn::filesystem_utility::permissions_0755);
  krbn::logger::get_logger()->info("karabiner-core-service (daemon) version {0} starting...", karabiner_version);

  daemon_server server;
  while (!g_terminate.load()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
  }

  krbn::logger::get_logger()->info("karabiner-core-service (daemon) shutting down.");
  return 0;
}

int run_agent() {
  if (!krbn::constants::get_user_log_directory().empty()) {
    krbn::logger::set_async_rotating_logger(
        "core_service_agent",
        krbn::constants::get_user_log_directory() / "core_service_agent.log",
        krbn::filesystem_utility::permissions_0700);
  }
  auto backend = krbn::linux_desktop::create_desktop_backend();
  krbn::logger::get_logger()->info("karabiner-core-service (agent) version {0} starting with backend: {1}",
                                   karabiner_version, backend->name());

  krbn::core_service_daemon_client client;
  std::atomic<bool> connected{false};
  client.connected.connect([&] { connected.store(true); });
  client.closed.connect([&] { connected.store(false); });
  client.async_start();

  krbn::application last_app;
  pqrs::osx::input_source::properties last_is;
  bool first_tick = true;

  while (!g_terminate.load()) {
    if (connected.load()) {
      if (auto win = backend->get_active_window()) {
        krbn::application app;
        if (!win->wm_class.empty()) app.set_bundle_identifier(win->wm_class);
        if (!win->exe_path.empty()) app.set_file_path(win->exe_path);
        if (win->pid > 0) app.set_pid(win->pid);
        app.set_detection_source(krbn::application::detection_source::workspace);

        if (first_tick || app != last_app) {
          last_app = app;
          client.async_frontmost_application_changed(app);
        }
      }

      auto is = backend->get_input_source();
      if (first_tick || is != last_is) {
        last_is = is;
        client.async_input_source_changed(std::make_shared<pqrs::osx::input_source::properties>(is));
      }

      first_tick = false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
  }

  client.async_stop();
  return 0;
}

} // namespace

int main(int argc, const char* argv[]) {
  signal(SIGINT, signal_handler);
  signal(SIGTERM, signal_handler);
  signal(SIGPIPE, SIG_IGN);

  auto scoped_dispatcher_manager = krbn::dispatcher_utility::initialize_dispatchers();

  bool force_agent = false;
  for (int i = 1; i < argc; ++i) {
    if (std::string(argv[i]) == "--agent") {
      force_agent = true;
    }
  }

  if (!force_agent && geteuid() == 0) {
    return run_daemon();
  }
  return run_agent();
}
