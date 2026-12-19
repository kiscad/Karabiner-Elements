#pragma once

// Linux device_grabber: connects udev_device_monitor + evdev_device_entry + uinput_virtual_hid_device
// to the full 5-stage Karabiner-Elements C++ manipulator pipeline.

#include "caps_lock_led_override_manager.hpp"
#include "connected_devices.hpp"
#include "console_user_server_peer.hpp"
#include "constants.hpp"
#include "core_configuration/core_configuration.hpp"
#include "core_service/daemon/core_service_daemon_state_manager.hpp"
#include "core_service/daemon/device_grabber_details/device_key_code_manipulator_manager.hpp"
#include "core_service/daemon/device_grabber_details/fn_function_keys_manipulator_manager.hpp"
#include "core_service/daemon/device_grabber_details/simple_modifications_manipulator_manager.hpp"
#include "event_queue.hpp"
#include "filesystem_utility.hpp"
#include "krbn_notification_center.hpp"
#include "linux/hid/evdev_device_entry.hpp"
#include "linux/hid/udev_device_monitor.hpp"
#include "linux/hid/uinput_virtual_hid_device.hpp"
#include "logger.hpp"
#include "manipulator/condition_factory.hpp"
#include "manipulator/manipulator_factory.hpp"
#include "manipulator/manipulator_managers_connector.hpp"
#include "manipulator/manipulators/post_event_to_virtual_devices/post_event_to_virtual_devices.hpp"
#include "monitor/configuration_monitor.hpp"
#include "notification_message_manager.hpp"
#include "types.hpp"
#include <memory>
#include <nod/nod.hpp>
#include <pqrs/dispatcher.hpp>
#include <unordered_map>
#include <unordered_set>

namespace krbn::linux_core_service {

class linux_device_grabber final : public pqrs::dispatcher::extra::dispatcher_client {
  pqrs::dispatcher::extra::dispatcher_client_constructor_exception_guard dispatcher_client_constructor_guard_{*this};

public:
  nod::signal<void()> connected_devices_changed;
  nod::signal<void(const std::string&)> notification_message_changed;

  linux_device_grabber(const linux_device_grabber&) = delete;

  linux_device_grabber(std::weak_ptr<console_user_server_peer> weak_console_user_server_peer,
                       std::weak_ptr<core_service::daemon::core_service_daemon_state_manager> weak_state_manager)
      : weak_console_user_server_peer_(std::move(weak_console_user_server_peer)),
        weak_state_manager_(std::move(weak_state_manager)),
        core_configuration_(std::make_shared<core_configuration::core_configuration>()) {
    dispatcher_client_constructor_guard_.initialize([&] {
      notification_message_manager_ = std::make_shared<notification_message_manager>();
      notification_message_manager_->notification_message_changed.connect(
          [this](const auto& msg) {
            notification_message_changed(msg);
          });

      caps_lock_led_override_manager_ = std::make_shared<caps_lock_led_override_manager>();
      caps_lock_led_override_manager_->override_changed.connect([this](auto&&) {
        enqueue_to_dispatcher([this] { update_caps_lock_led(); });
      });

      device_key_code_manipulator_manager_ =
          std::make_shared<core_service::daemon::device_grabber_details::device_key_code_manipulator_manager>();
      simple_modifications_manipulator_manager_ =
          std::make_shared<core_service::daemon::device_grabber_details::simple_modifications_manipulator_manager>();
      complex_modifications_manipulator_manager_ = std::make_shared<manipulator::manipulator_manager>();
      fn_function_keys_manipulator_manager_ =
          std::make_shared<core_service::daemon::device_grabber_details::fn_function_keys_manipulator_manager>();
      post_event_to_virtual_devices_manipulator_manager_ = std::make_shared<manipulator::manipulator_manager>();

      merged_input_event_queue_ = std::make_shared<event_queue::queue>();
      device_key_code_manipulated_event_queue_ = std::make_shared<event_queue::queue>();
      simple_modifications_applied_event_queue_ = std::make_shared<event_queue::queue>();
      complex_modifications_applied_event_queue_ = std::make_shared<event_queue::queue>();
      fn_function_keys_applied_event_queue_ = std::make_shared<event_queue::queue>();
      posted_event_queue_ = std::make_shared<event_queue::queue>();

      virtual_hid_client_ = std::make_shared<linux_hid::uinput_virtual_hid_device_client>();
      virtual_hid_client_->connected.connect([this] {
        pqrs::karabiner::driverkit::virtual_hid_device_service::virtual_hid_keyboard_parameters params;
        virtual_hid_client_->async_virtual_hid_keyboard_initialize(params);
        virtual_hid_client_->async_virtual_hid_pointing_initialize();
      });
      virtual_hid_client_->virtual_hid_keyboard_ready.connect([this](bool ready) {
        virtual_hid_devices_state_.set_virtual_hid_keyboard_ready(ready);
        if (ready) {
          grab_devices();
        }
      });
      virtual_hid_client_->virtual_hid_pointing_ready.connect([this](bool ready) {
        virtual_hid_devices_state_.set_virtual_hid_pointing_ready(ready);
        if (post_event_to_virtual_devices_manipulator_) {
          post_event_to_virtual_devices_manipulator_->set_virtual_hid_pointing_reports_enabled(ready);
        }
      });
      virtual_hid_client_->caps_lock_led_changed.connect([this](bool on) {
        caps_lock_led_state_ = on;
        auto event = event_queue::event::make_caps_lock_state_changed_event(on ? 1 : 0);
        merged_input_event_queue_->emplace_back_entry(event_queue::entry::parameters{
            .device_id = device_id(0),
            .event_time_stamp = event_queue::event_time_stamp(pqrs::osx::chrono::mach_absolute_time_point()),
            .event = event,
            .event_type = event_type::single,
            .state = event_queue::state::virtual_event,
        });
        manipulate(pqrs::osx::chrono::mach_absolute_time_point());
        update_caps_lock_led();
      });

      post_event_to_virtual_devices_manipulator_ =
          std::make_shared<manipulator::manipulators::post_event_to_virtual_devices::post_event_to_virtual_devices>(
              weak_console_user_server_peer_,
              notification_message_manager_,
              caps_lock_led_override_manager_);
      post_event_to_virtual_devices_manipulator_->set_virtual_hid_pointing_reports_enabled(false);
      post_event_to_virtual_devices_manipulator_manager_->push_back_manipulator(
          std::shared_ptr<manipulator::manipulators::base>(post_event_to_virtual_devices_manipulator_));

      manipulator_managers_connector_.emplace_back_connection(
          pqrs::make_weak(device_key_code_manipulator_manager_->get_manipulator_manager()),
          merged_input_event_queue_,
          device_key_code_manipulated_event_queue_);
      manipulator_managers_connector_.emplace_back_connection(
          pqrs::make_weak(simple_modifications_manipulator_manager_->get_manipulator_manager()),
          simple_modifications_applied_event_queue_);
      manipulator_managers_connector_.emplace_back_connection(
          complex_modifications_manipulator_manager_,
          complex_modifications_applied_event_queue_);
      manipulator_managers_connector_.emplace_back_connection(
          pqrs::make_weak(fn_function_keys_manipulator_manager_->get_manipulator_manager()),
          fn_function_keys_applied_event_queue_);
      manipulator_managers_connector_.emplace_back_connection(
          post_event_to_virtual_devices_manipulator_manager_,
          posted_event_queue_);

      input_event_arrived_connection_ = krbn_notification_center::get_instance().input_event_arrived.connect([this] {
        manipulate(pqrs::osx::chrono::mach_absolute_time_point());
      });

      udev_monitor_ = std::make_unique<linux_hid::udev_device_monitor>();
      udev_monitor_->device_matched.connect([this](const linux_hid::linux_device_info& info) {
        auto entry = std::make_shared<linux_hid::evdev_device_entry>(info, core_configuration_);
        entries_.insert_or_assign(info.id, entry);
        entry->set_temporarily_ignore(temporarily_ignored_device_ids_.contains(info.id));

        entry->hid_values_arrived.connect([this](auto& ent, auto&& event_queue_entries, bool seized) {
          handle_hid_values_arrived(ent, event_queue_entries, seized);
        });

        update_device_properties_in_environment();
        connected_devices_changed();
        grab_devices();
      });

      udev_monitor_->device_terminated.connect([this](device_id id) {
        if (auto it = entries_.find(id); it != entries_.end()) {
          // Stop delayed manipulators and flush every output associated with
          // the disappearing device before destroying its reader. This keeps
          // lazy modifiers, held mouse buttons, and device conditions from
          // leaking into the next physical connection.
          auto event = manipulator_managers_connector_.prepare_device_ungrabbed(id);
          merged_input_event_queue_->emplace_back_entry(event_queue::entry::parameters{
              .device_id = id,
              .event_time_stamp = event_queue::event_time_stamp(pqrs::osx::chrono::mach_absolute_time_point()),
              .event = event,
              .event_type = event_type::single,
              .state = event_queue::state::virtual_event,
          });
          manipulate(pqrs::osx::chrono::mach_absolute_time_point());
          it->second->async_stop();
          entries_.erase(it);
        }
        update_device_properties_in_environment();
        connected_devices_changed();
      });
    });
  }

  ~linux_device_grabber() override {
    detach_from_dispatcher([this] {
      input_event_arrived_connection_.disconnect();
      configuration_monitor_ = nullptr;
      udev_monitor_ = nullptr;
      for (auto& [id, entry] : entries_) {
        entry->async_stop();
      }
      entries_.clear();
      if (virtual_hid_client_) {
        virtual_hid_client_->async_stop();
        virtual_hid_client_ = nullptr;
      }
    });
  }

  void async_start(const std::optional<std::string>& user_core_configuration_file_path,
                   uid_t expected_owner) {
    enqueue_to_dispatcher([this, user_core_configuration_file_path, expected_owner] {
      virtual_hid_client_->async_start();
      udev_monitor_->async_start();

      configuration_monitor_ = std::make_unique<configuration_monitor>(
          user_core_configuration_file_path,
          expected_owner,
          core_configuration::error_handling::loose);

      configuration_monitor_->core_configuration_updated.connect([this](auto&& weak_config) {
        if (auto config = weak_config.lock()) {
          core_configuration_ = config;
          apply_configuration();
        }
      });

      configuration_monitor_->async_start();
    });
  }

  void async_set_frontmost_application(const application& app) {
    enqueue_to_dispatcher([this, app] {
      auto event = event_queue::event::make_frontmost_application_changed_event(app);
      merged_input_event_queue_->emplace_back_entry(event_queue::entry::parameters{
          .device_id = device_id(0),
          .event_time_stamp = event_queue::event_time_stamp(pqrs::osx::chrono::mach_absolute_time_point()),
          .event = event,
          .event_type = event_type::single,
          .state = event_queue::state::virtual_event,
      });
      manipulate(pqrs::osx::chrono::mach_absolute_time_point());
    });
  }

  void async_set_focused_ui_element(const focused_ui_element& el) {
    enqueue_to_dispatcher([this, el] {
      if (auto role = el.get_role()) {
        merged_input_event_queue_->get_manipulator_environment().set_variable(
            "system.focused_ui_element.role", manipulator_environment_variable_value(*role));
      }
      if (auto title = el.get_title()) {
        merged_input_event_queue_->get_manipulator_environment().set_variable(
            "system.focused_ui_element.title", manipulator_environment_variable_value(*title));
      }
    });
  }

  void async_set_input_source(const pqrs::osx::input_source::properties& props) {
    enqueue_to_dispatcher([this, props] {
      auto event = event_queue::event::make_input_source_changed_event(props);
      merged_input_event_queue_->emplace_back_entry(event_queue::entry::parameters{
          .device_id = device_id(0),
          .event_time_stamp = event_queue::event_time_stamp(pqrs::osx::chrono::mach_absolute_time_point()),
          .event = event,
          .event_type = event_type::single,
          .state = event_queue::state::virtual_event,
      });
      manipulate(pqrs::osx::chrono::mach_absolute_time_point());
    });
  }

  void async_set_system_preferences(const pqrs::osx::system_preferences::properties& props) {
    enqueue_to_dispatcher([this, props] {
      system_preferences_properties_ = props;
      apply_configuration();
    });
  }

  void async_set_variable(const manipulator_environment_variable_set_variable& variable) {
    enqueue_to_dispatcher([this, variable] {
      auto event = event_queue::event::make_set_variable_event(variable);
      merged_input_event_queue_->emplace_back_entry(event_queue::entry::parameters{
          .device_id = device_id(0),
          .event_time_stamp = event_queue::event_time_stamp(pqrs::osx::chrono::mach_absolute_time_point()),
          .event = event,
          .event_type = event_type::key_down,
          .state = event_queue::state::virtual_event,
      });
      manipulate(pqrs::osx::chrono::mach_absolute_time_point());
    });
  }

  void async_clear_user_variables() {
    enqueue_to_dispatcher([this] {
      auto& env = merged_input_event_queue_->get_manipulator_environment();
      for (const auto& name : env.get_variable_names()) {
        if (!name.starts_with("system.")) {
          env.unset_variable(name);
        }
      }
    });
  }

  void async_set_temporarily_ignored_device_ids(std::unordered_set<device_id> ids) {
    enqueue_to_dispatcher([this, ids = std::move(ids)] {
      temporarily_ignored_device_ids_ = ids;
      for (auto& [id, entry] : entries_) {
        entry->set_temporarily_ignore(temporarily_ignored_device_ids_.contains(id));
      }
      grab_devices();
    });
  }

  [[nodiscard]] connected_devices make_connected_devices() const {
    connected_devices result;
    for (const auto& [id, entry] : entries_) {
      result.push_back_device(entry->get_device_properties());
    }
    return result;
  }

  [[nodiscard]] nlohmann::json get_manipulator_environment_json() const {
    return merged_input_event_queue_->get_manipulator_environment().to_json();
  }

  [[nodiscard]] std::string get_notification_message() const {
    if (notification_message_manager_) {
      return notification_message_manager_->get_full_message();
    }
    return "";
  }

private:
  void apply_configuration() {
    for (auto& [id, entry] : entries_) {
      entry->set_core_configuration(core_configuration_);
    }

    const auto& profile = core_configuration_->get_selected_profile();

    // Update manipulator managers
    device_key_code_manipulator_manager_->update(profile);
    simple_modifications_manipulator_manager_->update(profile);
    fn_function_keys_manipulator_manager_->update(profile, system_preferences_properties_);

    complex_modifications_manipulator_manager_->invalidate_manipulators();
    for (const auto& rule : profile.get_complex_modifications()->get_rules()) {
      if (!rule->get_enabled()) {
        continue;
      }
      for (const auto& m_json : rule->get_manipulators()) {
        try {
          auto m = manipulator::manipulator_factory::make_manipulator(
              m_json->to_json(),
              m_json->get_parameters());
          complex_modifications_manipulator_manager_->push_back_manipulator(m);
        } catch (const std::exception& e) {
          logger::get_logger()->error("complex_modifications manipulator error: {0}", e.what());
        }
      }
    }

    manipulator_managers_connector_.set_manipulator_environment_core_configuration(core_configuration_);

    manipulate(pqrs::osx::chrono::mach_absolute_time_point());
    grab_devices();
  }

  void grab_devices() {
    if (!virtual_hid_devices_state_.get_virtual_hid_keyboard_ready()) {
      return;
    }

    bool disable_built_in_keyboard = false;
    for (const auto& [id, entry] : entries_) {
      if (entry->is_disable_built_in_keyboard_if_exists()) {
        disable_built_in_keyboard = true;
        break;
      }
    }

    for (auto& [id, entry] : entries_) {
      bool is_disabled = disable_built_in_keyboard && entry->get_device_properties()->get_is_built_in_keyboard();
      entry->set_disabled(is_disabled);

      if (entry->is_ignored_device() && !is_disabled) {
        entry->async_stop();
      } else {
        entry->async_start_grabbing();
      }
    }
  }

  void update_device_properties_in_environment() {
    for (const auto& [id, entry] : entries_) {
      merged_input_event_queue_->get_manipulator_environment().insert_device_properties(
          id, entry->get_device_properties());
    }
  }

  void update_caps_lock_led() {
    bool led_on = caps_lock_led_state_;
    if (auto ov = caps_lock_led_override_manager_->get_override()) {
      led_on = (*ov == led_state::on);
    }
    for (auto& [id, entry] : entries_) {
      auto d = core_configuration_->get_selected_profile().get_device(
          entry->get_device_properties()->get_device_identifiers());
      if (d->get_manipulate_caps_lock_led() && entry->seized()) {
        entry->set_caps_lock_led(led_on);
      }
    }
  }

  void handle_hid_values_arrived(linux_hid::evdev_device_entry& entry,
                                 event_queue::not_null_entries_ptr_t entries,
                                 bool seized) {
    if (!seized) {
      return;
    }

    if (entry.get_disabled()) {
      return;
    }

    for (const auto& e : *entries) {
      merged_input_event_queue_->push_back_entry(*e);
    }

    manipulate(pqrs::osx::chrono::mach_absolute_time_point());
  }

  void manipulate(absolute_time_point now) {
    manipulator_managers_connector_.manipulate(now, core_configuration_);
    posted_event_queue_->clear_events();
    post_event_to_virtual_devices_manipulator_->async_post_events(virtual_hid_client_);
  }

  std::weak_ptr<console_user_server_peer> weak_console_user_server_peer_;
  std::weak_ptr<core_service::daemon::core_service_daemon_state_manager> weak_state_manager_;
  pqrs::not_null_shared_ptr_t<const core_configuration::core_configuration> core_configuration_;
  pqrs::osx::system_preferences::properties system_preferences_properties_;

  std::shared_ptr<notification_message_manager> notification_message_manager_;
  std::shared_ptr<caps_lock_led_override_manager> caps_lock_led_override_manager_;
  std::shared_ptr<core_service::daemon::device_grabber_details::device_key_code_manipulator_manager> device_key_code_manipulator_manager_;
  std::shared_ptr<core_service::daemon::device_grabber_details::simple_modifications_manipulator_manager> simple_modifications_manipulator_manager_;
  std::shared_ptr<manipulator::manipulator_manager> complex_modifications_manipulator_manager_;
  std::shared_ptr<core_service::daemon::device_grabber_details::fn_function_keys_manipulator_manager> fn_function_keys_manipulator_manager_;
  std::shared_ptr<manipulator::manipulator_manager> post_event_to_virtual_devices_manipulator_manager_;
  std::shared_ptr<manipulator::manipulators::post_event_to_virtual_devices::post_event_to_virtual_devices> post_event_to_virtual_devices_manipulator_;

  std::shared_ptr<event_queue::queue> merged_input_event_queue_;
  std::shared_ptr<event_queue::queue> device_key_code_manipulated_event_queue_;
  std::shared_ptr<event_queue::queue> simple_modifications_applied_event_queue_;
  std::shared_ptr<event_queue::queue> complex_modifications_applied_event_queue_;
  std::shared_ptr<event_queue::queue> fn_function_keys_applied_event_queue_;
  std::shared_ptr<event_queue::queue> posted_event_queue_;
  manipulator::manipulator_managers_connector manipulator_managers_connector_;

  std::shared_ptr<linux_hid::uinput_virtual_hid_device_client> virtual_hid_client_;
  virtual_hid_devices_state virtual_hid_devices_state_;
  std::unique_ptr<linux_hid::udev_device_monitor> udev_monitor_;
  std::unique_ptr<configuration_monitor> configuration_monitor_;
  std::unordered_map<device_id, pqrs::not_null_shared_ptr_t<linux_hid::evdev_device_entry>> entries_;
  std::unordered_set<device_id> temporarily_ignored_device_ids_;
  nod::scoped_connection input_event_arrived_connection_;
  bool caps_lock_led_state_{false};
};

} // namespace krbn::linux_core_service
