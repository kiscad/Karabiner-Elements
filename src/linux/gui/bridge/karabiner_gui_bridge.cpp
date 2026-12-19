// C ABI bridge shared library (libkarabiner_gui_bridge.so) for GTK4/Libadwaita Python GUI.
// Reuses Karabiner-Elements C++ core_configuration, settings_configuration_store,
// core_service_daemon_client, console_user_server_client, and services_utility.

#include "console_user_server_client.hpp"
#include "constants.hpp"
#include "core_configuration/core_configuration.hpp"
#include "core_service_daemon_client.hpp"
#include "dispatcher_utility.hpp"
#include "duktape_utility.hpp"
#include "filesystem_utility.hpp"
#include "json_utility.hpp"
#include "karabiner_version.h"
#include "logger.hpp"
#include "services_utility.hpp"
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <pqrs/thread_wait.hpp>
#include <string>
#include <chrono>

namespace {

std::mutex g_mutex;
std::shared_ptr<krbn::dispatcher_utility::scoped_dispatcher_manager> g_dispatcher;

// Destroy dispatcher cleanly only if explicitly needed; keep alive until process exit
// to prevent static destruction order segfaults in Python ctypes atexit.
void ensure_initialized() {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_dispatcher) {
    static auto* persistent_dispatcher =
        new std::shared_ptr<krbn::dispatcher_utility::scoped_dispatcher_manager>(
            krbn::dispatcher_utility::initialize_dispatchers());
    g_dispatcher = *persistent_dispatcher;
  }
}

char* alloc_cstr(const std::string& s) {
  char* p = static_cast<char*>(std::malloc(s.size() + 1));
  if (p) {
    std::memcpy(p, s.data(), s.size());
    p[s.size()] = '\0';
  }
  return p;
}

} // namespace

extern "C" {

void krbn_bridge_free_string(char* s) {
  std::free(s);
}

const char* krbn_bridge_version(void) {
  return karabiner_version;
}

char* krbn_bridge_get_user_config_path(void) {
  return alloc_cstr(krbn::constants::get_user_core_configuration_file_path().string());
}

char* krbn_bridge_get_user_assets_dir(void) {
  return alloc_cstr(krbn::constants::get_user_complex_modifications_assets_directory().string());
}

char* krbn_bridge_load_configuration_json(void) {
  ensure_initialized();
  auto path = krbn::constants::get_user_core_configuration_file_path();
  krbn::core_configuration::core_configuration config(
      path.string(),
      geteuid(),
      krbn::core_configuration::error_handling::loose);
  nlohmann::json result{
      {"ok", config.get_load_state() == krbn::core_configuration::core_configuration::load_state::loaded},
      {"parse_error", config.get_parse_error_message()},
      {"config", config.to_json()},
  };
  return alloc_cstr(result.dump());
}

char* krbn_bridge_save_configuration_json(const char* json_str) {
  ensure_initialized();
  try {
    auto parsed = krbn::json_utility::parse_jsonc(json_str ? json_str : "{}");
    auto path = krbn::constants::get_user_core_configuration_file_path();
    krbn::filesystem_utility::create_directories(path.parent_path());

    // Validate through core_configuration before saving
    auto tmp_path = path.string() + ".tmp";
    {
      std::ofstream ofs(tmp_path, std::ios::trunc);
      if (!ofs) {
        throw std::runtime_error("cannot open temporary configuration file");
      }
      ofs << krbn::json_utility::dump(parsed) << "\n";
      if (!ofs) {
        throw std::runtime_error("cannot write temporary configuration file");
      }
    }
    // The configuration can contain user-specific remapping rules. Keep the
    // same private mode used by core_configuration when the file is replaced.
    std::error_code permission_error;
    std::filesystem::permissions(tmp_path,
                                 krbn::filesystem_utility::permissions_0600,
                                 std::filesystem::perm_options::replace,
                                 permission_error);
    if (permission_error) {
      std::error_code remove_error;
      std::filesystem::remove(tmp_path, remove_error);
      throw std::system_error(permission_error, "cannot set configuration permissions");
    }
    krbn::core_configuration::core_configuration validated(
        tmp_path,
        geteuid(),
        krbn::core_configuration::error_handling::strict);

    if (validated.get_load_state() != krbn::core_configuration::core_configuration::load_state::loaded) {
      std::error_code ec;
      std::filesystem::remove(tmp_path, ec);
      nlohmann::json err{{"ok", false}, {"error", validated.get_parse_error_message()}};
      return alloc_cstr(err.dump());
    }

    std::error_code rename_error;
    std::filesystem::rename(tmp_path, path, rename_error);
    if (rename_error) {
      std::error_code remove_error;
      std::filesystem::remove(tmp_path, remove_error);
      throw std::system_error(rename_error, "cannot replace configuration file");
    }
    nlohmann::json ok{{"ok", true}};
    return alloc_cstr(ok.dump());
  } catch (const std::exception& e) {
    nlohmann::json err{{"ok", false}, {"error", e.what()}};
    return alloc_cstr(err.dump());
  }
}

char* krbn_bridge_eval_js_rule(const char* js_code) {
  try {
    auto res = krbn::duktape_utility::eval_string_to_json(js_code ? js_code : "", false);
    nlohmann::json out{{"ok", true}, {"json", res.json}};
    return alloc_cstr(out.dump());
  } catch (const std::exception& e) {
    nlohmann::json err{{"ok", false}, {"error", e.what()}};
    return alloc_cstr(err.dump());
  }
}

char* krbn_bridge_get_connected_devices_json(void) {
  ensure_initialized();
  try {
    auto wait = pqrs::make_thread_wait();
    nlohmann::json result = nlohmann::json::array();
    krbn::core_service_daemon_client client;

    client.connect_failed.connect([wait](auto&&) { wait->notify(); });
    client.connected.connect([&client] { client.async_observe_connected_devices(); });
    client.received.connect([wait, &result](krbn::operation_type op, const nlohmann::json& j) {
      if (op == krbn::operation_type::connected_devices && j.contains("connected_devices")) {
        result = j.at("connected_devices");
        wait->notify();
      }
    });

    client.async_start();
    wait->wait_notice_for(std::chrono::seconds(3));
    client.unregister_callbacks_and_detach();
    return alloc_cstr(result.dump());
  } catch (...) {
    return alloc_cstr("[]");
  }
}

char* krbn_bridge_get_manipulator_environment_json(void) {
  ensure_initialized();
  try {
    auto wait = pqrs::make_thread_wait();
    nlohmann::json result = nlohmann::json::object();
    krbn::core_service_daemon_client client;

    client.connect_failed.connect([wait](auto&&) { wait->notify(); });
    client.connected.connect([&client] { client.async_get_manipulator_environment(); });
    client.received.connect([wait, &result](krbn::operation_type op, const nlohmann::json& j) {
      if (op == krbn::operation_type::manipulator_environment && j.contains("manipulator_environment")) {
        result = j.at("manipulator_environment");
        wait->notify();
      }
    });

    client.async_start();
    wait->wait_notice_for(std::chrono::seconds(3));
    client.unregister_callbacks_and_detach();
    return alloc_cstr(result.dump());
  } catch (...) {
    return alloc_cstr("{}");
  }
}

char* krbn_bridge_get_frontmost_application_history_json(void) {
  ensure_initialized();
  try {
    auto wait = pqrs::make_thread_wait();
    nlohmann::json result = nlohmann::json::array();
    krbn::console_user_server_client client;

    client.connect_failed.connect([wait](auto&&) { wait->notify(); });
    client.connected.connect([&client] { client.async_get_frontmost_application_history(); });
    client.received.connect([wait, &result](krbn::operation_type op, const nlohmann::json& j) {
      if (op == krbn::operation_type::frontmost_application_history && j.contains("frontmost_application_history")) {
        result = j.at("frontmost_application_history");
        wait->notify();
      }
    });

    client.async_start();
    wait->wait_notice_for(std::chrono::seconds(3));
    client.unregister_callbacks_and_detach();
    return alloc_cstr(result.dump());
  } catch (...) {
    return alloc_cstr("[]");
  }
}

char* krbn_bridge_get_services_status_json(void) {
  nlohmann::json st{
      {"daemon_enabled", krbn::services_utility::core_daemons_enabled().value_or(false)},
      {"daemon_running", krbn::services_utility::core_daemons_running().value_or(false)},
      {"agent_enabled", krbn::services_utility::core_agents_enabled().value_or(false)},
      {"agent_running", krbn::services_utility::core_agents_running().value_or(false)},
  };
  return alloc_cstr(st.dump());
}

void krbn_bridge_clear_user_variables(void) {
  ensure_initialized();
  try {
    auto wait = pqrs::make_thread_wait();
    krbn::core_service_daemon_client client;
    client.connect_failed.connect([wait](auto&&) { wait->notify(); });
    client.connected.connect([&client, wait] {
      client.async_clear_user_variables();
      wait->notify();
    });
    client.async_start();
    wait->wait_notice_for(std::chrono::seconds(3));
    client.unregister_callbacks_and_detach();
  } catch (...) {}
}

void krbn_bridge_restart_services(void) {
  krbn::services_utility::restart_console_user_server_agent();
}

} // extern "C"
