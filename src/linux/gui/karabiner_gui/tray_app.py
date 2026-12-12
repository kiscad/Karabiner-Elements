"""Karabiner-Elements Linux System Tray & Notification daemon.

Implements org.kde.StatusNotifierItem + com.canonical.dbusmenu over Session D-Bus,
providing a crisp monochrome keycap icon and full interactive menu (Profile switcher,
Settings, EventViewer, Restart Services, Quit) compatible with Ubuntu GNOME
AppIndicator (ubuntu-appindicators@ubuntu.com) and Hyprland/Omarchy Waybar.
"""

from __future__ import annotations

import os
import subprocess
import sys
from pathlib import Path
from typing import Any

import gi

gi.require_version("Notify", "0.7")
from gi.repository import Gio, GLib, Notify

from karabiner_gui.bridge import KarabinerBridge, Localization

SNI_XML = """
<node>
  <interface name="org.kde.StatusNotifierItem">
    <property name="Category" type="s" access="read"/>
    <property name="Id" type="s" access="read"/>
    <property name="Title" type="s" access="read"/>
    <property name="Status" type="s" access="read"/>
    <property name="IconName" type="s" access="read"/>
    <property name="IconThemePath" type="s" access="read"/>
    <property name="IconPixmap" type="a(iiay)" access="read"/>
    <property name="OverlayIconName" type="s" access="read"/>
    <property name="AttentionIconName" type="s" access="read"/>
    <property name="ToolTip" type="(sa(iiay)ss)" access="read"/>
    <property name="Menu" type="o" access="read"/>
    <property name="ItemIsMenu" type="b" access="read"/>
    <method name="Activate">
      <arg name="x" type="i" direction="in"/>
      <arg name="y" type="i" direction="in"/>
    </method>
    <method name="SecondaryActivate">
      <arg name="x" type="i" direction="in"/>
      <arg name="y" type="i" direction="in"/>
    </method>
    <method name="ContextMenu">
      <arg name="x" type="i" direction="in"/>
      <arg name="y" type="i" direction="in"/>
    </method>
    <signal name="NewTitle"/>
    <signal name="NewIcon"/>
    <signal name="NewToolTip"/>
    <signal name="NewStatus">
      <arg name="status" type="s"/>
    </signal>
  </interface>
</node>
"""

DBUSMENU_XML = """
<node>
  <interface name="com.canonical.dbusmenu">
    <property name="Version" type="u" access="read"/>
    <property name="TextDirection" type="s" access="read"/>
    <property name="Status" type="s" access="read"/>
    <property name="IconThemePath" type="as" access="read"/>
    <method name="GetLayout">
      <arg name="parentId" type="i" direction="in"/>
      <arg name="recursionDepth" type="i" direction="in"/>
      <arg name="propertyNames" type="as" direction="in"/>
      <arg name="revision" type="u" direction="out"/>
      <arg name="layout" type="(ia{sv}av)" direction="out"/>
    </method>
    <method name="GetGroupProperties">
      <arg name="ids" type="ai" direction="in"/>
      <arg name="propertyNames" type="as" direction="in"/>
      <arg name="properties" type="a(ia{sv})" direction="out"/>
    </method>
    <method name="GetProperty">
      <arg name="id" type="i" direction="in"/>
      <arg name="name" type="s" direction="in"/>
      <arg name="value" type="v" direction="out"/>
    </method>
    <method name="Event">
      <arg name="id" type="i" direction="in"/>
      <arg name="eventId" type="s" direction="in"/>
      <arg name="data" type="v" direction="in"/>
      <arg name="timestamp" type="u" direction="in"/>
    </method>
    <method name="EventGroup">
      <arg name="events" type="a(isvu)" direction="in"/>
      <arg name="idErrors" type="ai" direction="out"/>
    </method>
    <method name="AboutToShow">
      <arg name="id" type="i" direction="in"/>
      <arg name="needUpdate" type="b" direction="out"/>
    </method>
    <method name="AboutToShowGroup">
      <arg name="ids" type="ai" direction="in"/>
      <arg name="updatesNeeded" type="ai" direction="out"/>
      <arg name="idErrors" type="ai" direction="out"/>
    </method>
    <signal name="LayoutUpdated">
      <arg name="revision" type="u"/>
      <arg name="parent" type="i"/>
    </signal>
  </interface>
</node>
"""

ID_TITLE = 1
ID_SEP1 = 2
ID_PROFILES_HEADER = 3
ID_PROFILE_BASE = 100
ID_SEP2 = 200
ID_SETTINGS = 201
ID_EVENT_VIEWER = 202
ID_SEP3 = 203
ID_RESTART = 204
ID_QUIT = 205


def _find_icon_theme_path() -> str:
    for p in [
        Path("/usr/share/karabiner-elements/icons"),
        Path("/usr/share/icons/hicolor/scalable/status"),
        Path(__file__).resolve().parents[4] / "packaging" / "common" / "icons",
    ]:
        if p.is_dir():
            return str(p)
    return ""


class KarabinerTray:
    def __init__(self, loop: GLib.MainLoop) -> None:
        self.loop = loop
        self.bridge = KarabinerBridge()
        self.loc = Localization("auto")
        self.icon_theme_path = _find_icon_theme_path()
        self.menu_revision = 1
        self.profiles: list[dict[str, Any]] = []
        self._refresh_profiles()

        Notify.init("Karabiner-Elements")
        self.bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
        self.bus_name = f"org.kde.StatusNotifierItem-{os.getpid()}-1"

        self._export_objects()
        self._own_name_id = Gio.bus_own_name_on_connection(
            self.bus,
            self.bus_name,
            Gio.BusNameOwnerFlags.NONE,
            self._on_name_acquired,
            None,
        )

        # Re-register automatically if StatusNotifierWatcher restarts (e.g. GNOME Shell reload)
        self.bus.signal_subscribe(
            "org.freedesktop.DBus",
            "org.freedesktop.DBus",
            "NameOwnerChanged",
            "/org/freedesktop/DBus",
            "org.kde.StatusNotifierWatcher",
            Gio.DBusSignalFlags.NONE,
            self._on_watcher_owner_changed,
        )

    def _refresh_profiles(self) -> None:
        try:
            cfg = self.bridge.load_configuration().get("config", {})
            self.profiles = cfg.get("profiles", [])
            ui_lang = cfg.get("global", {}).get("ui_language", "auto")
            self.loc = Localization(ui_lang)
        except Exception:
            self.profiles = []

    def _selected_profile_name(self) -> str:
        for p in self.profiles:
            if p.get("selected"):
                return str(p.get("name", "Default profile"))
        return "Default profile"

    def _export_objects(self) -> None:
        sni_info = Gio.DBusNodeInfo.new_for_xml(SNI_XML)
        self.bus.register_object(
            "/StatusNotifierItem",
            sni_info.interfaces[0],
            self._on_sni_method,
            self._on_sni_get_prop,
            None,
        )

        menu_info = Gio.DBusNodeInfo.new_for_xml(DBUSMENU_XML)
        self.bus.register_object(
            "/MenuBar",
            menu_info.interfaces[0],
            self._on_menu_method,
            self._on_menu_get_prop,
            None,
        )

    def _on_name_acquired(self, _conn: Gio.DBusConnection, _name: str) -> None:
        self._register_with_watcher()

    def _on_watcher_owner_changed(
        self, _conn: Gio.DBusConnection, _sender: str, _path: str, _iface: str, _sig: str, params: GLib.Variant
    ) -> None:
        _name, _old_owner, new_owner = params.unpack()
        if new_owner:
            self._register_with_watcher()

    def _register_with_watcher(self) -> None:
        try:
            self.bus.call_sync(
                "org.kde.StatusNotifierWatcher",
                "/StatusNotifierWatcher",
                "org.kde.StatusNotifierWatcher",
                "RegisterStatusNotifierItem",
                GLib.Variant("(s)", (self.bus_name,)),
                None,
                Gio.DBusCallFlags.NONE,
                2000,
                None,
            )
        except Exception as e:
            print(f"karabiner-tray: RegisterStatusNotifierItem failed: {e}", file=sys.stderr)

    # ---- StatusNotifierItem handlers ----

    def _on_sni_method(self, _conn, _sender, _path, _iface, method, _params, invocation) -> None:
        if method in ("Activate", "SecondaryActivate"):
            subprocess.Popen(["karabiner-settings"])
        invocation.return_value(None)

    def _on_sni_get_prop(self, _conn, _sender, _path, _iface, prop):
        profile_name = self._selected_profile_name()
        props = {
            "Category": GLib.Variant("s", "ApplicationStatus"),
            "Id": GLib.Variant("s", "karabiner-elements"),
            "Title": GLib.Variant("s", f"Karabiner-Elements ({profile_name})"),
            "Status": GLib.Variant("s", "Active"),
            "IconName": GLib.Variant("s", "karabiner-elements-symbolic"),
            "IconThemePath": GLib.Variant("s", self.icon_theme_path),
            "IconPixmap": GLib.Variant("a(iiay)", []),
            "OverlayIconName": GLib.Variant("s", ""),
            "AttentionIconName": GLib.Variant("s", ""),
            "ToolTip": GLib.Variant(
                "(sa(iiay)ss)",
                (
                    "karabiner-elements-symbolic",
                    [],
                    "Karabiner-Elements",
                    f"Profile: {profile_name}",
                ),
            ),
            "Menu": GLib.Variant("o", "/MenuBar"),
            "ItemIsMenu": GLib.Variant("b", True),
        }
        return props.get(prop)

    # ---- com.canonical.dbusmenu handlers ----

    def _build_menu_items(self) -> list[tuple[int, dict[str, GLib.Variant]]]:
        items: list[tuple[int, dict[str, GLib.Variant]]] = [
            (
                ID_TITLE,
                {
                    "label": GLib.Variant("s", f"Karabiner-Elements {self.bridge.version()}"),
                    "enabled": GLib.Variant("b", False),
                },
            ),
            (ID_SEP1, {"type": GLib.Variant("s", "separator")}),
            (
                ID_PROFILES_HEADER,
                {
                    "label": GLib.Variant("s", self.loc.t("menu_bar_extra.profiles", "Profiles")),
                    "enabled": GLib.Variant("b", False),
                },
            ),
        ]

        for idx, prof in enumerate(self.profiles):
            items.append(
                (
                    ID_PROFILE_BASE + idx,
                    {
                        "label": GLib.Variant("s", str(prof.get("name", f"Profile {idx + 1}"))),
                        "toggle-type": GLib.Variant("s", "radio"),
                        "toggle-state": GLib.Variant("i", 1 if prof.get("selected") else 0),
                    },
                )
            )

        items.extend(
            [
                (ID_SEP2, {"type": GLib.Variant("s", "separator")}),
                (ID_SETTINGS, {"label": GLib.Variant("s", self.loc.t("menu_bar_extra.settings", "Settings..."))}),
                (
                    ID_EVENT_VIEWER,
                    {"label": GLib.Variant("s", self.loc.t("menu_bar_extra.launch_event_viewer", "Launch EventViewer..."))},
                ),
                (ID_SEP3, {"type": GLib.Variant("s", "separator")}),
                (ID_RESTART, {"label": GLib.Variant("s", self.loc.t("menu_bar_extra.restart", "Restart Karabiner-Elements"))}),
                (ID_QUIT, {"label": GLib.Variant("s", self.loc.t("menu_bar_extra.quit", "Quit Tray"))}),
            ]
        )
        return items

    def _on_menu_get_prop(self, _conn, _sender, _path, _iface, prop):
        props = {
            "Version": GLib.Variant("u", 3),
            "TextDirection": GLib.Variant("s", "ltr"),
            "Status": GLib.Variant("s", "normal"),
            "IconThemePath": GLib.Variant("as", [self.icon_theme_path] if self.icon_theme_path else []),
        }
        return props.get(prop)

    def _on_menu_method(self, _conn, _sender, _path, _iface, method, params, invocation) -> None:
        if method == "GetLayout":
            self._refresh_profiles()
            children = [
                GLib.Variant("(ia{sv}av)", (item_id, props, []))
                for item_id, props in self._build_menu_items()
            ]
            root = (0, {"children-display": GLib.Variant("s", "submenu")}, children)
            invocation.return_value(GLib.Variant("(u(ia{sv}av))", (self.menu_revision, root)))
            return

        if method == "GetGroupProperties":
            ids, _prop_names = params.unpack()
            all_items = dict(self._build_menu_items())
            res = [(i, all_items[i]) for i in ids if i in all_items]
            invocation.return_value(GLib.Variant("(a(ia{sv}))", (res,)))
            return

        if method == "GetProperty":
            item_id, name = params.unpack()
            all_items = dict(self._build_menu_items())
            val = all_items.get(item_id, {}).get(name, GLib.Variant("s", ""))
            invocation.return_value(GLib.Variant("(v)", (val,)))
            return

        if method == "AboutToShow":
            self._refresh_profiles()
            self.menu_revision += 1
            invocation.return_value(GLib.Variant("(b)", (True,)))
            return

        if method == "AboutToShowGroup":
            ids = params.unpack()[0]
            self._refresh_profiles()
            self.menu_revision += 1
            invocation.return_value(GLib.Variant("(aiai)", (list(ids), [])))
            return

        if method == "Event":
            item_id, event_id, _data, _ts = params.unpack()
            if event_id == "clicked":
                self._handle_click(item_id)
            invocation.return_value(None)
            return

        if method == "EventGroup":
            events = params.unpack()[0]
            for item_id, event_id, _data, _ts in events:
                if event_id == "clicked":
                    self._handle_click(item_id)
            invocation.return_value(GLib.Variant("(ai)", ([],)))
            return

        invocation.return_value(None)

    def _handle_click(self, item_id: int) -> None:
        if ID_PROFILE_BASE <= item_id < ID_SEP2:
            idx = item_id - ID_PROFILE_BASE
            cfg_wrap = self.bridge.load_configuration()
            cfg = cfg_wrap.get("config", {})
            profs = cfg.get("profiles", [])
            if 0 <= idx < len(profs):
                for i, p in enumerate(profs):
                    p["selected"] = i == idx
                self.bridge.save_configuration(cfg)
                self._refresh_profiles()
                self.menu_revision += 1
                self.bus.emit_signal(
                    None,
                    "/MenuBar",
                    "com.canonical.dbusmenu",
                    "LayoutUpdated",
                    GLib.Variant("(ui)", (self.menu_revision, 0)),
                )
                self.bus.emit_signal(None, "/StatusNotifierItem", "org.kde.StatusNotifierItem", "NewToolTip", None)
        elif item_id == ID_SETTINGS:
            subprocess.Popen(["karabiner-settings"])
        elif item_id == ID_EVENT_VIEWER:
            subprocess.Popen(["karabiner-event-viewer"])
        elif item_id == ID_RESTART:
            self.bridge.restart_services()
        elif item_id == ID_QUIT:
            self.loop.quit()


def main() -> int:
    loop = GLib.MainLoop()
    _tray = KarabinerTray(loop)
    try:
        loop.run()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
