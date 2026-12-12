"""Karabiner-Elements Linux EventViewer (GTK4 + Libadwaita).

Captures keyboard events, mouse button presses/releases (button1..button16),
and vertical/horizontal scroll wheel events, alongside Frontmost Application,
Variables, and Connected Devices views.
"""

from __future__ import annotations

import json
import sys
from datetime import datetime

import gi

gi.require_version("Gtk", "4.0")
gi.require_version("Adw", "1")
from gi.repository import Adw, Gdk, Gio, GLib, Gtk

from karabiner_gui.bridge import KarabinerBridge


# Map GTK/GDK mouse button numbers to Karabiner pointing_button names.
# Note: On X11/Wayland, buttons 4-7 are legacy scroll wheel indices; side/extra
# buttons start at button 8 (BTN_SIDE -> button4), 9 (BTN_EXTRA -> button5), etc.
def gdk_button_to_karabiner_name(button: int) -> str:
    mapping = {
        1: "button1 (left)",
        2: "button3 (middle)",
        3: "button2 (right)",
        8: "button4 (side/back)",
        9: "button5 (extra/forward)",
        10: "button6",
        11: "button7",
        12: "button8",
        13: "button9",
        14: "button10",
        15: "button11",
        16: "button12",
    }
    return mapping.get(button, f"button{button}")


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
            ("events", "Input Events (Key & Mouse)"),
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
        ev_box = Gtk.Box(
            orientation=Gtk.Orientation.VERTICAL,
            spacing=8,
            margin_top=12,
            margin_bottom=12,
            margin_start=12,
            margin_end=12,
        )

        # Dedicated mouse & keyboard capture pad
        capture_frame = Gtk.Frame()
        capture_box = Gtk.Box(
            orientation=Gtk.Orientation.VERTICAL,
            spacing=4,
            margin_top=14,
            margin_bottom=14,
            margin_start=14,
            margin_end=14,
        )
        capture_title = Gtk.Label(
            label="Click, press mouse buttons, scroll, or type keys inside this area to inspect events",
            xalign=0.5,
        )
        capture_title.add_css_class("heading")
        capture_sub = Gtk.Label(
            label="Supports keyboard keys, multi-button mouse clicks (button1–button16), and vertical/horizontal scroll wheels",
            xalign=0.5,
        )
        capture_sub.add_css_class("dim-label")
        capture_box.append(capture_title)
        capture_box.append(capture_sub)
        capture_frame.set_child(capture_box)
        capture_frame.set_focusable(True)
        ev_box.append(capture_frame)

        # Mouse button click capture (button=0 listens to ALL mouse buttons)
        click_ctrl = Gtk.GestureClick()
        click_ctrl.set_button(0)
        click_ctrl.connect("pressed", self._on_mouse_pressed)
        click_ctrl.connect("released", self._on_mouse_released)
        capture_frame.add_controller(click_ctrl)

        # Mouse scroll wheel capture (both vertical and horizontal)
        scroll_ctrl = Gtk.EventControllerScroll.new(
            Gtk.EventControllerScrollFlags.BOTH_AXES | Gtk.EventControllerScrollFlags.DISCRETE
        )
        scroll_ctrl.connect("scroll", self._on_mouse_scroll)
        capture_frame.add_controller(scroll_ctrl)

        # Toolbar for log options
        opt_box = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=12)
        self.capture_scroll_chk = Gtk.CheckButton(label="Capture scroll wheel events", active=True)
        opt_box.append(self.capture_scroll_chk)
        clear_btn = Gtk.Button(label="Clear")
        clear_btn.connect("clicked", lambda *_: self.events_tv.get_buffer().set_text(""))
        opt_box.append(clear_btn)
        ev_box.append(opt_box)

        self.events_tv = Gtk.TextView(editable=False, monospace=True)
        sc_ev = Gtk.ScrolledWindow(vexpand=True)
        sc_ev.set_child(self.events_tv)
        ev_box.append(sc_ev)
        self.stack.add_named(ev_box, "events")

        # Key capture controller on window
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

    def _append_event_line(self, line: str) -> None:
        buf = self.events_tv.get_buffer()
        buf.insert(buf.get_end_iter(), line + "\n")
        mark = buf.get_insert()
        self.events_tv.scroll_to_mark(mark, 0.0, False, 0.0, 1.0)

    def _on_nav(self, _lb: Gtk.ListBox, row: Gtk.ListBoxRow | None) -> None:
        if row:
            self.stack.set_visible_child_name(row.page_id)

    def _on_key_event(
        self,
        _ctrl: Gtk.EventControllerKey,
        keyval: int,
        keycode: int,
        state: Gdk.ModifierType,
        kind: str,
    ) -> bool:
        key_name = Gdk.keyval_name(keyval) or str(keyval)
        ts = datetime.now().strftime("%H:%M:%S.%f")[:-3]
        self._append_event_line(
            f"[{ts}] {kind:12s}  key={key_name:<22s}  keycode={keycode:<4d}  mods=0x{int(state):x}"
        )
        return False

    def _on_mouse_pressed(self, gesture: Gtk.GestureClick, _n_press: int, x: float, y: float) -> None:
        btn = gesture.get_current_button()
        ts = datetime.now().strftime("%H:%M:%S.%f")[:-3]
        krbn_name = gdk_button_to_karabiner_name(btn)
        self._append_event_line(
            f"[{ts}] {'button_down':12s}  pointing_button={krbn_name:<22s}  gdk_btn={btn:<3d}  pos=({int(x)},{int(y)})"
        )

    def _on_mouse_released(self, gesture: Gtk.GestureClick, _n_press: int, x: float, y: float) -> None:
        btn = gesture.get_current_button()
        ts = datetime.now().strftime("%H:%M:%S.%f")[:-3]
        krbn_name = gdk_button_to_karabiner_name(btn)
        self._append_event_line(
            f"[{ts}] {'button_up':12s}  pointing_button={krbn_name:<22s}  gdk_btn={btn:<3d}  pos=({int(x)},{int(y)})"
        )

    def _on_mouse_scroll(self, _ctrl: Gtk.EventControllerScroll, dx: float, dy: float) -> bool:
        if not self.capture_scroll_chk.get_active():
            return False
        ts = datetime.now().strftime("%H:%M:%S.%f")[:-3]
        self._append_event_line(
            f"[{ts}] {'mouse_wheel':12s}  horizontal_wheel={dx:+.2f}  vertical_wheel={dy:+.2f}"
        )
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
