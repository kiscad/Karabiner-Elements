"""Karabiner-Elements Linux Tray & Notification daemon (D-Bus StatusNotifierItem + libnotify).

Compatible with Ubuntu GNOME AppIndicator and Hyprland/Omarchy Waybar.
"""

from __future__ import annotations

import subprocess
import sys

import gi

gi.require_version("Notify", "0.7")
from gi.repository import Gio, GLib, Notify

from karabiner_gui.bridge import KarabinerBridge

SNI_XML = """
<node>
  <interface name="org.kde.StatusNotifierItem">
    <property name="Category" type="s" access="read"/>
    <property name="Id" type="s" access="read"/>
    <property name="Title" type="s" access="read"/>
    <property name="Status" type="s" access="read"/>
    <property name="IconName" type="s" access="read"/>
    <property name="ItemIsMenu" type="b" access="read"/>
    <method name="Activate">
      <arg name="x" type="i" direction="in"/>
      <arg name="y" type="i" direction="in"/>
    </method>
  </interface>
</node>
"""


class KarabinerTray:
    def __init__(self) -> None:
        self.bridge = KarabinerBridge()
        Notify.init("Karabiner-Elements")
        self.bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
        self._register_sni()

    def _register_sni(self) -> None:
        node_info = Gio.DBusNodeInfo.new_for_xml(SNI_XML)
        self.bus.register_object(
            "/StatusNotifierItem",
            node_info.interfaces[0],
            self._on_method_call,
            self._on_get_property,
            None,
        )
        try:
            self.bus.call_sync(
                "org.kde.StatusNotifierWatcher",
                "/StatusNotifierWatcher",
                "org.kde.StatusNotifierWatcher",
                "RegisterStatusNotifierItem",
                GLib.Variant("(s)", (self.bus.get_unique_name(),)),
                None,
                Gio.DBusCallFlags.NONE,
                1000,
                None,
            )
        except Exception:
            pass

    def _on_method_call(self, _conn, _sender, _path, _iface, method, _params, invocation) -> None:
        if method == "Activate":
            subprocess.Popen(["karabiner-settings"])
        invocation.return_value(None)

    def _on_get_property(self, _conn, _sender, _path, _iface, prop):
        props = {
            "Category": GLib.Variant("s", "ApplicationStatus"),
            "Id": GLib.Variant("s", "karabiner-elements"),
            "Title": GLib.Variant("s", "Karabiner-Elements"),
            "Status": GLib.Variant("s", "Active"),
            "IconName": GLib.Variant("s", "input-keyboard"),
            "ItemIsMenu": GLib.Variant("b", False),
        }
        return props.get(prop)


def main() -> int:
    _tray = KarabinerTray()
    loop = GLib.MainLoop()
    try:
        loop.run()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
