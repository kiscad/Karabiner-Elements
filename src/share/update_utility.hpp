#pragma once

#include "logger.hpp"
#include "monitor/configuration_monitor.hpp"
#include <cstdlib>
#if defined(__APPLE__)
#include <pqrs/osx/workspace.hpp>
#endif
#include <string>

namespace krbn {
class update_utility final {
public:
  static void check_for_updates_in_background() {
    launch_updater("checkForUpdatesInBackground", false);
  }

  static void check_for_updates_stable_only() {
    launch_updater("checkForUpdatesStableOnly", true);
  }

  static void check_for_updates_with_beta_version() {
    launch_updater("checkForUpdatesWithBetaVersion", true);
  }

private:
  static void launch_updater(const std::string& argument,
                             bool activates) {
#if defined(__linux__)
    static_cast<void>(argument);
    static_cast<void>(activates);
    logger::get_logger()->info("Linux updates are managed via the system package manager.");
#else
    system("/usr/bin/killall -KILL Karabiner-Updater");

    pqrs::osx::workspace::open_application_by_bundle_path(
        "/Applications/Karabiner-Elements.app/Contents/Helpers/Karabiner-Updater.app",
        pqrs::osx::workspace::open_configuration{
            .activates = activates,
            .adds_to_recent_items = false,
            .arguments = {argument}});
#endif
  }
};
} // namespace krbn
