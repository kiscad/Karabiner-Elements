"""Karabiner-Elements Linux Settings Window (GTK4 + Libadwaita)."""

from __future__ import annotations

import json
import subprocess
import sys
from pathlib import Path
from typing import Any

import gi

gi.require_version("Gtk", "4.0")
gi.require_version("Adw", "1")
from gi.repository import Adw, Gio, GLib, Gtk

from karabiner_gui.bridge import KarabinerBridge, Localization, load_simple_modifications_catalog
from karabiner_gui.key_picker import KeyCatalog, KeyPickerButton


class SettingsWindow(Adw.ApplicationWindow):
    def __init__(self, app: Adw.Application) -> None:
        super().__init__(application=app)
        self.bridge = KarabinerBridge()
        self.config_wrapper = self.bridge.load_configuration()
        self.config: dict[str, Any] = self.config_wrapper.get("config", {})
        ui_lang = self.config.get("global", {}).get("ui_language", "auto")
        self.loc = Localization(ui_lang)
        self.catalog = load_simple_modifications_catalog()
        self.key_catalog = KeyCatalog(self.catalog, self.loc)

        self.set_title(f"Karabiner-Elements {self.bridge.version()}")
        self.set_default_size(1100, 680)

        self.toast_overlay = Adw.ToastOverlay()
        self.set_content(self.toast_overlay)

        split = Adw.NavigationSplitView()
        self.toast_overlay.set_child(split)

        # Sidebar
        sidebar_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        sidebar_header = Adw.HeaderBar()
        sidebar_header.set_show_end_title_buttons(False)
        sidebar_box.append(sidebar_header)

        self.sidebar_list = Gtk.ListBox()
        self.sidebar_list.add_css_class("navigation-sidebar")
        self.sidebar_list.connect("row-selected", self._on_nav_selected)

        self.pages = [
            ("simple", self.loc.t("settings.sidebar.item.simple_modifications", "Simple Modifications")),
            ("fn", self.loc.t("settings.sidebar.item.function_keys", "Function Keys")),
            ("complex", self.loc.t("settings.sidebar.item.complex_modifications", "Complex Modifications")),
            ("parameters", self.loc.t("settings.sidebar.item.parameters", "Parameters")),
            ("devices", self.loc.t("settings.sidebar.item.devices", "Devices")),
            ("virtual_kb", self.loc.t("settings.sidebar.item.virtual_keyboard", "Virtual Keyboard")),
            ("profiles", self.loc.t("settings.sidebar.item.profiles", "Profiles")),
            ("ui", self.loc.t("settings.sidebar.item.ui", "UI")),
            ("misc", self.loc.t("settings.sidebar.item.misc", "Misc & Services")),
            ("log", self.loc.t("settings.sidebar.item.log", "Log")),
        ]
        for page_id, title in self.pages:
            row = Gtk.ListBoxRow()
            row.page_id = page_id
            lbl = Gtk.Label(label=title, xalign=0, margin_start=12, margin_end=12, margin_top=8, margin_bottom=8)
            row.set_child(lbl)
            self.sidebar_list.append(row)

        sidebar_scroll = Gtk.ScrolledWindow(vexpand=True)
        sidebar_scroll.set_child(self.sidebar_list)
        sidebar_box.append(sidebar_scroll)
        split.set_sidebar(Adw.NavigationPage.new(sidebar_box, "Karabiner-Elements"))

        # Content stack
        content_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        content_header = Adw.HeaderBar()
        self.page_title = Adw.WindowTitle(title="Karabiner-Elements", subtitle=self.bridge.user_config_path())
        content_header.set_title_widget(self.page_title)

        reload_btn = Gtk.Button(icon_name="view-refresh-symbolic", tooltip_text="Reload")
        reload_btn.connect("clicked", lambda *_: self._reload_all())
        content_header.pack_end(reload_btn)
        content_box.append(content_header)

        self.stack = Gtk.Stack()
        self.stack.set_vexpand(True)
        content_box.append(self.stack)
        split.set_content(Adw.NavigationPage.new(content_box, "Settings"))

        self._rebuild_pages()
        self.sidebar_list.select_row(self.sidebar_list.get_row_at_index(0))

    def _extract_key_choices(self) -> list[str]:
        keys: list[str] = []
        for item in self.catalog:
            if "data" in item and isinstance(item["data"], list):
                for entry in item["data"]:
                    if isinstance(entry, dict) and "key_code" in entry:
                        keys.append(entry["key_code"])
        if not keys:
            keys = ["caps_lock", "escape", "left_control", "left_option", "left_command", "left_shift", "return_or_enter", "tab", "spacebar"]
        return sorted(set(keys))

    def _selected_profile(self) -> dict[str, Any]:
        profiles = self.config.setdefault("profiles", [])
        for p in profiles:
            if p.get("selected"):
                return p
        if not profiles:
            profiles.append({"name": "Default profile", "selected": True})
        profiles[0]["selected"] = True
        return profiles[0]

    def _save(self, toast_msg: str = "Saved") -> None:
        res = self.bridge.save_configuration(self.config)
        if res.get("ok"):
            self.toast_overlay.add_toast(Adw.Toast.new(toast_msg))
        else:
            self.toast_overlay.add_toast(Adw.Toast.new(f"Save failed: {res.get('error', 'unknown')}"))

    def _reload_all(self) -> None:
        self.config_wrapper = self.bridge.load_configuration()
        self.config = self.config_wrapper.get("config", {})
        self._rebuild_pages()
        self.toast_overlay.add_toast(Adw.Toast.new("Reloaded configuration"))

    def _on_nav_selected(self, _lb: Gtk.ListBox, row: Gtk.ListBoxRow | None) -> None:
        if row is None:
            return
        self.stack.set_visible_child_name(row.page_id)

    def _rebuild_pages(self) -> None:
        child = self.stack.get_first_child()
        while child:
            nxt = child.get_next_sibling()
            self.stack.remove(child)
            child = nxt

        self.stack.add_named(self._build_simple_page("simple_modifications", "Simple Modifications"), "simple")
        self.stack.add_named(self._build_simple_page("fn_function_keys", "Function Keys"), "fn")
        self.stack.add_named(self._build_complex_page(), "complex")
        self.stack.add_named(self._build_parameters_page(), "parameters")
        self.stack.add_named(self._build_devices_page(), "devices")
        self.stack.add_named(self._build_virtual_kb_page(), "virtual_kb")
        self.stack.add_named(self._build_profiles_page(), "profiles")
        self.stack.add_named(self._build_ui_page(), "ui")
        self.stack.add_named(self._build_misc_page(), "misc")
        self.stack.add_named(self._build_log_page(), "log")

    def _wrap_scroll(self, widget: Gtk.Widget) -> Gtk.ScrolledWindow:
        sc = Gtk.ScrolledWindow(vexpand=True, hexpand=True)
        clamp = Adw.Clamp(maximum_size=900, margin_top=16, margin_bottom=24, margin_start=16, margin_end=16)
        clamp.set_child(widget)
        sc.set_child(clamp)
        return sc

    def _build_simple_page(self, field: str, title: str) -> Gtk.Widget:
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        group = Adw.PreferencesGroup(title=title)
        box.append(group)

        profile = self._selected_profile()
        mods: list[dict[str, Any]] = profile.setdefault(field, [])
        page_name = "simple" if field == "simple_modifications" else "fn"

        for idx, m in enumerate(mods):
            row_box = Gtk.Box(
                orientation=Gtk.Orientation.HORIZONTAL,
                spacing=8,
                margin_top=6,
                margin_bottom=6,
                margin_start=8,
                margin_end=8,
            )

            from_picker = KeyPickerButton(
                self.key_catalog,
                is_from=True,
                selected_data=m.get("from"),
                placeholder="From key / mouse button...",
                on_selected=lambda data, i=idx: self._update_simple_mod(field, i, "from", data[0]),
            )
            arrow = Gtk.Label(label="→")
            to_picker = KeyPickerButton(
                self.key_catalog,
                is_from=False,
                selected_data=m.get("to"),
                placeholder="To key / mouse button...",
                on_selected=lambda data, i=idx: self._update_simple_mod(field, i, "to", data),
            )
            del_btn = Gtk.Button(icon_name="user-trash-symbolic", valign=Gtk.Align.CENTER)
            del_btn.connect("clicked", lambda _b, i=idx: self._delete_simple_mod(field, i))

            row_box.append(from_picker)
            row_box.append(arrow)
            row_box.append(to_picker)
            row_box.append(del_btn)
            row = Gtk.ListBoxRow(activatable=False, selectable=False)
            row.set_child(row_box)
            group.add(row)

        add_group = Adw.PreferencesGroup(title=self.loc.t("shared.action.add_item", "Add item"))
        add_box = Gtk.Box(
            orientation=Gtk.Orientation.HORIZONTAL,
            spacing=8,
            margin_top=6,
            margin_bottom=6,
            margin_start=8,
            margin_end=8,
        )
        new_from_picker = KeyPickerButton(
            self.key_catalog,
            is_from=True,
            placeholder="Select From key / mouse button...",
        )
        new_to_picker = KeyPickerButton(
            self.key_catalog,
            is_from=False,
            placeholder="Select To key / mouse button...",
        )
        add_btn = Gtk.Button(label=self.loc.t("shared.action.add_item", "Add item"))
        add_btn.add_css_class("suggested-action")

        def on_add(_btn: Gtk.Button) -> None:
            if new_from_picker.selected_data and new_to_picker.selected_data:
                mods.append({"from": new_from_picker.selected_data[0], "to": new_to_picker.selected_data})
                self._save("Added modification")
                self._rebuild_pages()
                self.stack.set_visible_child_name(page_name)
            else:
                self.toast_overlay.add_toast(Adw.Toast.new("Please select both From and To keys"))

        add_btn.connect("clicked", on_add)
        add_box.append(new_from_picker)
        add_box.append(Gtk.Label(label="→"))
        add_box.append(new_to_picker)
        add_box.append(add_btn)
        add_row = Gtk.ListBoxRow(activatable=False, selectable=False)
        add_row.set_child(add_box)
        add_group.add(add_row)
        box.append(add_group)
        return self._wrap_scroll(box)

    def _update_simple_mod(self, field: str, index: int, side: str, value: Any) -> None:
        mods = self._selected_profile().setdefault(field, [])
        if 0 <= index < len(mods):
            mods[index][side] = value
            self._save("Updated modification")

    def _delete_simple_mod(self, field: str, index: int) -> None:
        mods = self._selected_profile().setdefault(field, [])
        if 0 <= index < len(mods):
            mods.pop(index)
            self._save("Removed modification")
            self._rebuild_pages()
            self.stack.set_visible_child_name("simple" if field == "simple_modifications" else "fn")

    def _build_complex_page(self) -> Gtk.Widget:
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        group = Adw.PreferencesGroup(title="Complex Modifications Rules")
        box.append(group)

        profile = self._selected_profile()
        cm = profile.setdefault("complex_modifications", {})
        rules: list[dict[str, Any]] = cm.setdefault("rules", [])

        for idx, rule in enumerate(rules):
            desc = rule.get("description", f"Rule #{idx + 1}")
            row = Adw.ActionRow(title=desc, subtitle=f"{len(rule.get('manipulators', []))} manipulator(s)")
            sw = Gtk.Switch(active=rule.get("enabled", True), valign=Gtk.Align.CENTER)

            def on_toggle(switch: Gtk.Switch, _pspec: Any, r: dict[str, Any] = rule) -> None:
                r["enabled"] = switch.get_active()
                self._save("Updated rule")

            sw.connect("notify::active", on_toggle)
            row.add_suffix(sw)

            del_btn = Gtk.Button(icon_name="user-trash-symbolic", valign=Gtk.Align.CENTER)
            del_btn.connect("clicked", lambda _b, i=idx: self._delete_complex_rule(i))
            row.add_suffix(del_btn)
            group.add(row)

        # Quick JSON rule editor
        editor_group = Adw.PreferencesGroup(title="Add Rule (JSON)")
        tv = Gtk.TextView(monospace=True, wrap_mode=Gtk.WrapMode.WORD_CHAR)
        tv.set_size_request(-1, 180)
        tv.get_buffer().set_text(
            json.dumps(
                {
                    "description": "Change caps_lock to escape if pressed alone, left_control if held",
                    "manipulators": [
                        {
                            "type": "basic",
                            "from": {"key_code": "caps_lock", "modifiers": {"optional": ["any"]}},
                            "to": [{"key_code": "left_control"}],
                            "to_if_alone": [{"key_code": "escape"}],
                        }
                    ],
                },
                indent=2,
            )
        )
        frame = Gtk.Frame()
        frame.set_child(tv)
        editor_group.add(frame)

        add_rule_btn = Gtk.Button(label="Add Rule", margin_top=8)
        add_rule_btn.add_css_class("suggested-action")

        def on_add_rule(_btn: Gtk.Button) -> None:
            buf = tv.get_buffer()
            text = buf.get_text(buf.get_start_iter(), buf.get_end_iter(), True)
            try:
                rule_obj = json.loads(text)
                rules.append(rule_obj)
                self._save("Added complex modification rule")
                self._rebuild_pages()
                self.stack.set_visible_child_name("complex")
            except Exception as e:
                self.toast_overlay.add_toast(Adw.Toast.new(f"Invalid JSON: {e}"))

        add_rule_btn.connect("clicked", on_add_rule)
        box.append(editor_group)
        box.append(add_rule_btn)
        return self._wrap_scroll(box)

    def _delete_complex_rule(self, idx: int) -> None:
        rules = self._selected_profile().setdefault("complex_modifications", {}).setdefault("rules", [])
        if 0 <= idx < len(rules):
            rules.pop(idx)
            self._save("Removed rule")
            self._rebuild_pages()
            self.stack.set_visible_child_name("complex")

    def _build_parameters_page(self) -> Gtk.Widget:
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        group = Adw.PreferencesGroup(title="Complex Modifications Parameters (ms)")
        box.append(group)

        params = self._selected_profile().setdefault("complex_modifications", {}).setdefault("parameters", {})
        fields = [
            ("basic.simultaneous_threshold_milliseconds", "Simultaneous threshold (ms)", 50),
            ("basic.to_if_alone_timeout_milliseconds", "to_if_alone timeout (ms)", 1000),
            ("basic.to_if_held_down_threshold_milliseconds", "to_if_held_down threshold (ms)", 500),
            ("basic.to_delayed_action_delay_milliseconds", "to_delayed_action delay (ms)", 500),
            ("mouse_motion_to_scroll.speed", "Mouse motion to scroll speed (%)", 100),
        ]
        for key, label, default_val in fields:
            adj = Gtk.Adjustment(value=params.get(key, default_val), lower=0, upper=10000, step_increment=10)
            row = Adw.SpinRow(title=label, adjustment=adj)

            def on_val(r: Adw.SpinRow, _pspec: Any, k: str = key) -> None:
                params[k] = int(r.get_value())
                self._save("Updated parameter")

            row.connect("notify::value", on_val)
            group.add(row)
        return self._wrap_scroll(box)

    def _find_or_create_device_config(self, identifiers: dict[str, Any]) -> dict[str, Any]:
        profile = self._selected_profile()
        devices_cfg: list[dict[str, Any]] = profile.setdefault("devices", [])
        match_keys = ("vendor_id", "product_id", "is_keyboard", "is_pointing_device", "is_game_pad", "is_consumer")
        for cfg in devices_cfg:
            c_id = cfg.get("identifiers", {})
            if all(c_id.get(k) == identifiers.get(k) for k in match_keys):
                return cfg
        new_cfg = {
            "identifiers": {k: identifiers.get(k) for k in match_keys if k in identifiers},
            "ignore": bool(identifiers.get("is_pointing_device") and not identifiers.get("is_keyboard")),
        }
        devices_cfg.append(new_cfg)
        return new_cfg

    def _build_devices_page(self) -> Gtk.Widget:
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        group = Adw.PreferencesGroup(
            title="Connected Devices",
            description="Enable 'Modify events' on your mouse to remap mouse buttons and scroll wheel.",
        )
        box.append(group)

        devices = self.bridge.connected_devices()
        if not devices:
            group.add(Adw.ActionRow(title="No devices reported (ensure karabiner-core-service is running)"))
        else:
            for d in devices:
                ident = d.get("device_identifiers") or d.get("identifiers") or {}
                title = d.get("product") or f"VID:0x{ident.get('vendor_id', 0):04x} PID:0x{ident.get('product_id', 0):04x}"
                kinds = [k for k in ("is_keyboard", "is_pointing_device", "is_game_pad", "is_consumer") if ident.get(k)]
                subtitle = f"{d.get('transport', '')} | {', '.join(kinds)}"

                profile = self._selected_profile()
                default_ignore = bool(ident.get("is_pointing_device") and not ident.get("is_keyboard"))
                is_ignored = default_ignore
                match_keys = ("vendor_id", "product_id", "is_keyboard", "is_pointing_device", "is_game_pad", "is_consumer")
                for cfg in profile.get("devices", []):
                    c_id = cfg.get("identifiers", {})
                    if all(c_id.get(k) == ident.get(k) for k in match_keys):
                        is_ignored = bool(cfg.get("ignore", default_ignore))
                        break

                row = Adw.SwitchRow(title=title, subtitle=subtitle, active=not is_ignored)

                def on_modify_toggle(r: Adw.SwitchRow, _pspec: Any, dev_ident: dict[str, Any] = ident) -> None:
                    cfg = self._find_or_create_device_config(dev_ident)
                    cfg["ignore"] = not r.get_active()
                    self._save("Updated device modification state")

                row.connect("notify::active", on_modify_toggle)
                group.add(row)
        return self._wrap_scroll(box)

    def _build_virtual_kb_page(self) -> Gtk.Widget:
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        group = Adw.PreferencesGroup(title="Virtual Keyboard")
        box.append(group)

        vhk = self._selected_profile().setdefault("virtual_hid_keyboard", {})
        kb_types = Gtk.StringList.new(["ansi", "iso", "jis"])
        type_row = Adw.ComboRow(title="Keyboard type", model=kb_types)
        current_type = vhk.get("keyboard_type_v2", "ansi")
        if current_type in ("ansi", "iso", "jis"):
            type_row.set_selected(["ansi", "iso", "jis"].index(current_type))

        def on_type(r: Adw.ComboRow, _pspec: Any) -> None:
            vhk["keyboard_type_v2"] = ["ansi", "iso", "jis"][r.get_selected()]
            self._save("Updated keyboard type")

        type_row.connect("notify::selected", on_type)
        group.add(type_row)

        adj = Gtk.Adjustment(value=vhk.get("mouse_key_xy_scale", 100), lower=10, upper=500, step_increment=10)
        scale_row = Adw.SpinRow(title="Mouse key XY scale (%)", adjustment=adj)
        scale_row.connect("notify::value", lambda r, _: (vhk.__setitem__("mouse_key_xy_scale", int(r.get_value())), self._save()))
        group.add(scale_row)
        return self._wrap_scroll(box)

    def _build_profiles_page(self) -> Gtk.Widget:
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        group = Adw.PreferencesGroup(title="Profiles")
        box.append(group)

        profiles = self.config.setdefault("profiles", [])
        for idx, prof in enumerate(profiles):
            row = Adw.ActionRow(title=prof.get("name", f"Profile {idx + 1}"))
            if prof.get("selected"):
                row.set_subtitle("Active")
            else:
                sel_btn = Gtk.Button(label="Select", valign=Gtk.Align.CENTER)
                sel_btn.connect("clicked", lambda _b, i=idx: self._select_profile(i))
                row.add_suffix(sel_btn)
            group.add(row)

        add_box = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        name_entry = Gtk.Entry(placeholder_text="New profile name", hexpand=True)
        add_btn = Gtk.Button(label="Add Profile")
        add_btn.add_css_class("suggested-action")

        def on_add(_b: Gtk.Button) -> None:
            name = name_entry.get_text().strip()
            if name:
                profiles.append({"name": name, "selected": False})
                self._save("Added profile")
                self._rebuild_pages()
                self.stack.set_visible_child_name("profiles")

        add_btn.connect("clicked", on_add)
        add_box.append(name_entry)
        add_box.append(add_btn)
        box.append(add_box)
        return self._wrap_scroll(box)

    def _select_profile(self, idx: int) -> None:
        for i, p in enumerate(self.config.setdefault("profiles", [])):
            p["selected"] = i == idx
        self._save("Switched profile")
        self._rebuild_pages()
        self.stack.set_visible_child_name("profiles")

    def _build_ui_page(self) -> Gtk.Widget:
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        group = Adw.PreferencesGroup(title="UI & Tray")
        box.append(group)

        g = self.config.setdefault("global", {})
        for key, label, default in [
            ("show_in_menu_bar", "Show icon in system tray", True),
            ("show_profile_name_in_menu_bar", "Show profile name in tray", False),
            ("enable_notification_window", "Enable notification window", True),
        ]:
            row = Adw.SwitchRow(title=label, active=g.get(key, default))
            row.connect("notify::active", lambda r, _, k=key: (g.__setitem__(k, r.get_active()), self._save()))
            group.add(row)
        return self._wrap_scroll(box)

    def _build_misc_page(self) -> Gtk.Widget:
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        group = Adw.PreferencesGroup(title="Linux Systemd Services")
        box.append(group)

        st = self.bridge.services_status()
        group.add(Adw.ActionRow(title="karabiner-core-service (daemon)", subtitle="Running" if st.get("daemon_running") else "Stopped"))
        group.add(Adw.ActionRow(title="karabiner-console-user-server (user)", subtitle="Running" if st.get("agent_running") else "Stopped"))

        restart_btn = Gtk.Button(label="Restart User Services")
        restart_btn.connect("clicked", lambda *_: (self.bridge.restart_services(), self.toast_overlay.add_toast(Adw.Toast.new("Restarted user services"))))
        box.append(restart_btn)
        return self._wrap_scroll(box)

    def _build_log_page(self) -> Gtk.Widget:
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=8)
        tv = Gtk.TextView(editable=False, monospace=True)
        try:
            out = subprocess.check_output(
                ["journalctl", "-u", "karabiner-core-service.service", "-n", "100", "--no-pager"],
                stderr=subprocess.STDOUT,
                text=True,
                timeout=3,
            )
        except Exception as e:
            out = f"Unable to read journalctl: {e}"
        tv.get_buffer().set_text(out)
        sc = Gtk.ScrolledWindow(vexpand=True, hexpand=True)
        sc.set_child(tv)
        box.append(sc)
        return box


class SettingsApp(Adw.Application):
    def __init__(self) -> None:
        super().__init__(application_id="org.pqrs.Karabiner.Settings", flags=Gio.ApplicationFlags.DEFAULT_FLAGS)

    def do_activate(self) -> None:
        win = self.props.active_window or SettingsWindow(self)
        win.present()


def main() -> int:
    app = SettingsApp()
    return app.run(sys.argv)


if __name__ == "__main__":
    raise SystemExit(main())
