"""Karabiner-Elements Linux EventViewer (GTK4 + Libadwaita)."""

from __future__ import annotations

import json
import sys
from datetime import datetime

import gi

gi.require_version("Gtk", "4.0")
gi.require_version("Adw", "1")
from gi.repository import Adw, Gdk, Gio, GLib, Gtk

from karabiner_gui.bridge import KarabinerBridge


class EventViewerWindow(Adw.ApplicationWindow):
    def __init__(self, app: Adw.Application) -> None:
        super().__init__(application=app)
        self.bridge = KarabinerBridge()
        self.set_title(f"Karabiner-EventViewer {self.bridge.version()}")
        self.set_default_size(1100, 650)

        split = Adw.NavigationSplitView()
        self.set_content(split)

        sidebar_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        sidebar_header = Adw.HeaderBar()
        sidebar_header.set_show_end_title_buttons(False)
        sidebar_box.append(sidebar_header)

        self.sidebar = Gtk.ListBox()
        self.sidebar.add_css_class("navigation-sidebar")
        self.sidebar.connect("row-selected", self._on_nav)

        for pid, label in [
            ("events", "Input Events"),
            ("frontmost", "Frontmost Application"),
            ("variables", "Variables"),
            ("devices", "Devices"),
        ]:
            row = Gtk.ListBoxRow()
            row.page_id = pid
            row.set_child(Gtk.Label(label=label, xalign=0, margin_start=12, margin_top=8, margin_bottom=8))
            self.sidebar.append(row)

        sidebar_box.append(self.sidebar)
        split.set_sidebar(Adw.NavigationPage.new(sidebar_box, "EventViewer"))

        content_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        header = Adw.HeaderBar()
        refresh_btn = Gtk.Button(icon_name="view-refresh-symbolic", tooltip_text="Refresh")
        refresh_btn.connect("clicked", lambda *_: self._refresh_state())
        header.pack_end(refresh_btn)
        content_box.append(header)

        self.stack = Gtk.Stack(vexpand=True)
        content_box.append(self.stack)
        split.set_content(Adw.NavigationPage.new(content_box, "Details"))

        # Events tab
        ev_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=8, margin_top=12, margin_bottom=12, margin_start=12, margin_end=12)
        ev_box.append(Gtk.Label(label="Focus this window and press keys to inspect events:", xalign=0))
        self.events_tv = Gtk.TextView(editable=False, monospace=True)
        sc_ev = Gtk.ScrolledWindow(vexpand=True)
        sc_ev.set_child(self.events_tv)
        ev_box.append(sc_ev)
        clear_btn = Gtk.Button(label="Clear")
        clear_btn.connect("clicked", lambda *_: self.events_tv.get_buffer().set_text(""))
        ev_box.append(clear_btn)
        self.stack.add_named(ev_box, "events")

        # Key capture controller
        key_ctrl = Gtk.EventControllerKey()
        key_ctrl.connect("key-pressed", self._on_key_event, "key_down")
        key_ctrl.connect("key-released", self._on_key_event, "key_up")
        self.add_controller(key_ctrl)

        # State views
        self.frontmost_tv = Gtk.TextView(editable=False, monospace=True)
        self.variables_tv = Gtk.TextView(editable=False, monospace=True)
        self.devices_tv = Gtk.TextView(editable=False, monospace=True)

        for name, tv in [
            ("frontmost", self.frontmost_tv),
            ("variables", self.variables_tv),
            ("devices", self.devices_tv),
        ]:
            sc = Gtk.ScrolledWindow(vexpand=True, margin_top=12, margin_bottom=12, margin_start=12, margin_end=12)
            sc.set_child(tv)
            self.stack.add_named(sc, name)

        self.sidebar.select_row(self.sidebar.get_row_at_index(0))
        self._refresh_state()
        GLib.timeout_add_seconds(2, self._periodic_refresh)

    def _on_nav(self, _lb: Gtk.ListBox, row: Gtk.ListBoxRow | None) -> None:
        if row:
            self.stack.set_visible_child_name(row.page_id)

    def _on_key_event(self, _ctrl: Gtk.EventControllerKey, keyval: int, keycode: int, state: Gdk.ModifierType, kind: str) -> bool:
        key_name = Gdk.keyval_name(keyval) or str(keyval)
        ts = datetime.now().strftime("%H:%M:%S.%f")[:-3]
        line = f"[{ts}] {kind:8s}  key={key_name:<20s}  keycode={keycode:<4d}  mods=0x{int(state):x}\n"
        buf = self.events_tv.get_buffer()
        buf.insert(buf.get_end_iter(), line)
        return False

    def _refresh_state(self) -> None:
        self.frontmost_tv.get_buffer().set_text(json.dumps(self.bridge.frontmost_application_history(), indent=2))
        self.variables_tv.get_buffer().set_text(json.dumps(self.bridge.manipulator_environment(), indent=2))
        self.devices_tv.get_buffer().set_text(json.dumps(self.bridge.connected_devices(), indent=2))

    def _periodic_refresh(self) -> bool:
        self._refresh_state()
        return True


class EventViewerApp(Adw.Application):
    def __init__(self) -> None:
        super().__init__(application_id="org.pqrs.Karabiner.EventViewer", flags=Gio.ApplicationFlags.DEFAULT_FLAGS)

    def do_activate(self) -> None:
        win = self.props.active_window or EventViewerWindow(self)
        win.present()


def main() -> int:
    app = EventViewerApp()
    return app.run(sys.argv)


if __name__ == "__main__":
    raise SystemExit(main())
