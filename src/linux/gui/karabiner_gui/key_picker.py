"""Categorized Key & Mouse Picker Popover for Karabiner-Elements Linux Settings.

Loads the official simple_modifications.json catalog (23 categories: Modifier keys,
Controls and symbols, Arrow keys, Letter keys, Number keys, Function keys, Media
controls, Mouse buttons, Mouse keys, etc.) and localizes labels via Localization.
Clicking a button opens a searchable, category-partitioned popover so users never
have to type key names (solving the a<->b swap catch-22).
"""

from __future__ import annotations

import json
from dataclasses import dataclass
from typing import Any, Callable

import gi

gi.require_version("Gtk", "4.0")
from gi.repository import Gtk

from karabiner_gui.bridge import Localization


@dataclass
class PickerEntry:
    category: str
    label: str
    data: list[dict[str, Any]]
    not_from: bool = False
    not_to: bool = False

    def display_code(self) -> str:
        if not self.data:
            return ""
        first = self.data[0]
        if len(self.data) == 1 and len(first) == 1:
            return str(next(iter(first.values())))
        return json.dumps(self.data[0], ensure_ascii=False)

    def matches_query(self, q: str) -> bool:
        ql = q.lower()
        return (
            ql in self.label.lower()
            or ql in self.category.lower()
            or ql in self.display_code().lower()
        )


FRIENDLY_PC_KEY_LABELS: dict[str, dict[str, str]] = {
    "left_control": {"en": "Left Ctrl (left_control)", "zh-Hans": "左 Ctrl (left_control)"},
    "right_control": {"en": "Right Ctrl (right_control)", "zh-Hans": "右 Ctrl (right_control)"},
    "left_shift": {"en": "Left Shift (left_shift)", "zh-Hans": "左 Shift (left_shift)"},
    "right_shift": {"en": "Right Shift (right_shift)", "zh-Hans": "右 Shift (right_shift)"},
    "left_option": {"en": "Left Alt (left_option)", "zh-Hans": "左 Alt (left_option)"},
    "right_option": {"en": "Right Alt (right_option)", "zh-Hans": "右 Alt (right_option)"},
    "left_command": {"en": "Left Super / Win (left_command)", "zh-Hans": "左 Super / Win 键 (left_command)"},
    "right_command": {"en": "Right Super / Win (right_command)", "zh-Hans": "右 Super / Win 键 (right_command)"},
    "delete_or_backspace": {"en": "Backspace (delete_or_backspace)", "zh-Hans": "退格键 Backspace (delete_or_backspace)"},
    "delete_forward": {"en": "Delete (delete_forward)", "zh-Hans": "删除键 Delete (delete_forward)"},
    "return_or_enter": {"en": "Enter (return_or_enter)", "zh-Hans": "回车键 Enter (return_or_enter)"},
    "application": {"en": "Menu / Application (application)", "zh-Hans": "菜单键 Menu (application)"},
    "print_screen": {"en": "Print Screen (print_screen)", "zh-Hans": "截屏键 Print Screen (print_screen)"},
}

FRIENDLY_MOUSE_BUTTON_LABELS: dict[str, dict[str, str]] = {
    "button1": {"en": "Left Click (button1)", "zh-Hans": "鼠标左键 (button1)"},
    "button2": {"en": "Right Click (button2)", "zh-Hans": "鼠标右键 (button2)"},
    "button3": {"en": "Middle Click / Wheel Press (button3)", "zh-Hans": "鼠标中键 / 滚轮按下 (button3)"},
    "button4": {"en": "Side Back Button (button4)", "zh-Hans": "鼠标侧键 - 后退 (button4)"},
    "button5": {"en": "Side Forward Button (button5)", "zh-Hans": "鼠标侧键 - 前进 (button5)"},
    "button6": {"en": "Extra Button 6 (button6)", "zh-Hans": "鼠标扩展键 6 (button6)"},
    "button7": {"en": "Extra Button 7 (button7)", "zh-Hans": "鼠标扩展键 7 (button7)"},
    "button8": {"en": "Extra Button 8 (button8)", "zh-Hans": "鼠标扩展键 8 (button8)"},
}


class KeyCatalog:
    def __init__(self, raw_catalog: list[dict[str, Any]], loc: Localization) -> None:
        self.categories: list[str] = []
        self.entries: list[PickerEntry] = []
        self._by_category: dict[str, list[PickerEntry]] = {}
        self._json_to_label: dict[str, str] = {}

        current_cat = loc.t("settings.key_picker.others", "Others")
        for item in raw_catalog:
            if "category_localization_key" in item:
                current_cat = loc.t(item["category_localization_key"], item["category_localization_key"])
                if current_cat not in self._by_category:
                    self.categories.append(current_cat)
                    self._by_category[current_cat] = []
                continue

            data = item.get("data")
            if not isinstance(data, list) or not data:
                continue

            # Limit pointing_button entries to button1..button16 (Linux evdev BTN_MOUSE range)
            # and provide human-friendly PC keyboard & mouse button names.
            kc_name = data[0].get("key_code") if len(data) == 1 and isinstance(data[0], dict) else None
            pb_name = data[0].get("pointing_button") if len(data) == 1 and isinstance(data[0], dict) else None
            if isinstance(pb_name, str) and pb_name.startswith("button"):
                try:
                    btn_num = int(pb_name[len("button"):])
                except ValueError:
                    btn_num = 0
                if btn_num > 16:
                    continue

            label_key = item.get("label_localization_key")
            if kc_name in FRIENDLY_PC_KEY_LABELS:
                friendly = FRIENDLY_PC_KEY_LABELS[kc_name]
                label = friendly.get(loc.language) or friendly["en"]
            elif pb_name in FRIENDLY_MOUSE_BUTTON_LABELS:
                friendly = FRIENDLY_MOUSE_BUTTON_LABELS[pb_name]
                label = friendly.get(loc.language) or friendly["en"]
            elif label_key:
                label = loc.t(label_key, label_key)
            else:
                label = item.get("label") or json.dumps(data[0], ensure_ascii=False)

            entry = PickerEntry(
                category=current_cat,
                label=label,
                data=data,
                not_from=bool(item.get("not_from", False)),
                not_to=bool(item.get("not_to", False)),
            )
            if current_cat not in self._by_category:
                self.categories.append(current_cat)
                self._by_category[current_cat] = []
            self._by_category[current_cat].append(entry)
            self.entries.append(entry)

            canonical = json.dumps(data, sort_keys=True, ensure_ascii=False)
            self._json_to_label.setdefault(canonical, label)
            if len(data) == 1:
                single = json.dumps(data[0], sort_keys=True, ensure_ascii=False)
                self._json_to_label.setdefault(single, label)

    def categories_for(self, is_from: bool) -> list[str]:
        result: list[str] = []
        for cat in self.categories:
            if any(self._allowed(e, is_from) for e in self._by_category.get(cat, [])):
                result.append(cat)
        return result

    def entries_for(self, category: str, is_from: bool) -> list[PickerEntry]:
        return [e for e in self._by_category.get(category, []) if self._allowed(e, is_from)]

    def search(self, query: str, is_from: bool) -> list[PickerEntry]:
        return [e for e in self.entries if self._allowed(e, is_from) and e.matches_query(query)]

    def label_for_data(self, obj: Any) -> str:
        if obj is None:
            return ""
        canonical = json.dumps(obj, sort_keys=True, ensure_ascii=False)
        if canonical in self._json_to_label:
            return self._json_to_label[canonical]
        if isinstance(obj, list) and len(obj) == 1:
            single = json.dumps(obj[0], sort_keys=True, ensure_ascii=False)
            if single in self._json_to_label:
                return self._json_to_label[single]
        if isinstance(obj, dict) and len(obj) == 1:
            return str(next(iter(obj.values())))
        if isinstance(obj, list) and len(obj) == 1 and isinstance(obj[0], dict) and len(obj[0]) == 1:
            return str(next(iter(obj[0].values())))
        return json.dumps(obj, ensure_ascii=False)

    @staticmethod
    def _allowed(entry: PickerEntry, is_from: bool) -> bool:
        if is_from and entry.not_from:
            return False
        if not is_from and entry.not_to:
            return False
        return True


class KeyPickerButton(Gtk.MenuButton):
    """Button that opens a two-pane categorized key/mouse selector popover."""

    def __init__(
        self,
        catalog: KeyCatalog,
        is_from: bool,
        selected_data: Any | None = None,
        placeholder: str = "Select key / mouse button...",
        on_selected: Callable[[list[dict[str, Any]]], None] | None = None,
    ) -> None:
        super().__init__()
        self.catalog = catalog
        self.is_from = is_from
        self.placeholder = placeholder
        self.on_selected = on_selected
        self.selected_data: list[dict[str, Any]] | None = None

        self._label_widget = Gtk.Label(xalign=0, ellipsize=3)  # PANGO_ELLIPSIZE_END
        box = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=6)
        box.append(self._label_widget)
        box.append(Gtk.Image.new_from_icon_name("pan-down-symbolic"))
        self.set_child(box)
        self.set_hexpand(True)

        self.set_selected_data(selected_data)

        self._popover = Gtk.Popover()
        self._popover.set_size_request(560, 420)
        self._popover.connect("show", self._on_popover_show)
        self.set_popover(self._popover)
        self._built = False

    def set_selected_data(self, data: Any | None) -> None:
        if data is None:
            self.selected_data = None
            self._label_widget.set_label(self.placeholder)
            return
        if isinstance(data, dict):
            self.selected_data = [data]
        elif isinstance(data, list):
            self.selected_data = data
        else:
            self.selected_data = None
        lbl = self.catalog.label_for_data(data)
        self._label_widget.set_label(lbl or self.placeholder)

    def _on_popover_show(self, _popover: Gtk.Popover) -> None:
        if not self._built:
            self._build_popover_ui()
            self._built = True
        self._search_entry.set_text("")
        self._search_entry.grab_focus()

    def _build_popover_ui(self) -> None:
        root = Gtk.Box(
            orientation=Gtk.Orientation.VERTICAL,
            spacing=8,
            margin_top=8,
            margin_bottom=8,
            margin_start=8,
            margin_end=8,
        )

        self._search_entry = Gtk.SearchEntry(placeholder_text="Search key, mouse button, or category...")
        self._search_entry.connect("search-changed", self._on_search_changed)
        root.append(self._search_entry)

        paned = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8, vexpand=True)
        root.append(paned)

        # Left pane: Categories
        self._cat_list = Gtk.ListBox()
        self._cat_list.add_css_class("navigation-sidebar")
        self._cat_list.connect("row-selected", self._on_category_selected)
        for cat in self.catalog.categories_for(self.is_from):
            row = Gtk.ListBoxRow()
            row.category_name = cat
            row.set_child(Gtk.Label(label=cat, xalign=0, margin_start=8, margin_end=8, margin_top=6, margin_bottom=6))
            self._cat_list.append(row)

        cat_scroll = Gtk.ScrolledWindow(vexpand=True)
        cat_scroll.set_size_request(200, -1)
        cat_scroll.set_child(self._cat_list)
        paned.append(cat_scroll)

        paned.append(Gtk.Separator(orientation=Gtk.Orientation.VERTICAL))

        # Right pane: Entries
        self._item_list = Gtk.ListBox()
        self._item_list.set_selection_mode(Gtk.SelectionMode.NONE)
        self._item_list.connect("row-activated", self._on_item_activated)

        item_scroll = Gtk.ScrolledWindow(vexpand=True, hexpand=True)
        item_scroll.set_child(self._item_list)
        paned.append(item_scroll)

        self._popover.set_child(root)

        first_cat = self._cat_list.get_row_at_index(0)
        if first_cat is not None:
            self._cat_list.select_row(first_cat)

    def _populate_items(self, entries: list[PickerEntry], show_category: bool = False) -> None:
        child = self._item_list.get_first_child()
        while child is not None:
            nxt = child.get_next_sibling()
            self._item_list.remove(child)
            child = nxt

        for entry in entries:
            row = Gtk.ListBoxRow()
            row.entry_data = entry.data
            row_box = Gtk.Box(
                orientation=Gtk.Orientation.VERTICAL,
                spacing=2,
                margin_start=8,
                margin_end=8,
                margin_top=6,
                margin_bottom=6,
            )
            lbl = Gtk.Label(label=entry.label, xalign=0)
            row_box.append(lbl)
            sub_text = f"{entry.category}  ·  {entry.display_code()}" if show_category else entry.display_code()
            sub = Gtk.Label(label=sub_text, xalign=0)
            sub.add_css_class("dim-label")
            sub.add_css_class("caption")
            row_box.append(sub)
            row.set_child(row_box)
            self._item_list.append(row)

    def _on_category_selected(self, _lb: Gtk.ListBox, row: Gtk.ListBoxRow | None) -> None:
        if row is None or self._search_entry.get_text().strip():
            return
        self._populate_items(self.catalog.entries_for(row.category_name, self.is_from), show_category=False)

    def _on_search_changed(self, entry: Gtk.SearchEntry) -> None:
        q = entry.get_text().strip()
        if q:
            self._populate_items(self.catalog.search(q, self.is_from), show_category=True)
        else:
            sel = self._cat_list.get_selected_row()
            if sel is not None:
                self._populate_items(self.catalog.entries_for(sel.category_name, self.is_from), show_category=False)

    def _on_item_activated(self, _lb: Gtk.ListBox, row: Gtk.ListBoxRow) -> None:
        data = getattr(row, "entry_data", None)
        if data is None:
            return
        self.set_selected_data(data)
        self._popover.popdown()
        if self.on_selected is not None:
            self.on_selected(data)
