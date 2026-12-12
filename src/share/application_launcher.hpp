#pragma once

#include <cstdlib>
#if defined(__APPLE__)
#include <pqrs/osx/workspace.hpp>
#endif

namespace krbn {
class application_launcher final {
public:
  static void launch_event_viewer() {
#if defined(__linux__)
    static_cast<void>(system("nohup karabiner-event-viewer >/dev/null 2>&1 &"));
#else
    pqrs::osx::workspace::open_application_by_bundle_path("/Applications/Karabiner-EventViewer.app");
#endif
  }

  static void launch_settings() {
#if defined(__linux__)
    static_cast<void>(system("nohup karabiner-settings >/dev/null 2>&1 &"));
#else
    pqrs::osx::workspace::open_application_by_bundle_path("/Applications/Karabiner-Elements.app");
#endif
  }

  static void launch_settings_without_activation() {
#if defined(__linux__)
    launch_settings();
#else
    pqrs::osx::workspace::open_application_by_bundle_path(
        "/Applications/Karabiner-Elements.app",
        pqrs::osx::workspace::open_configuration{
            .activates = false,
        });
#endif
  }

  static void killall_settings() {
#if defined(__linux__)
    static_cast<void>(system("pkill -f karabiner-settings >/dev/null 2>&1 || true"));
#else
    system("/usr/bin/killall -KILL Karabiner-Elements");
#endif
  }

  static void launch_uninstaller() {
#if defined(__linux__)
    // On Ubuntu/Linux, package removal is handled by apt / package manager.
#else
    // Use nohup because uninstaller kill the Settings Window.
    system("/usr/bin/nohup osascript '/Applications/Karabiner-Elements.app/Contents/Resources/uninstaller.applescript' >/dev/null 2>&1 &");
#endif
  }
};
} // namespace krbn
