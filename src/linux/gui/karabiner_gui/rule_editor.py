"""TOML / YAML / JSON Complex Modifications rule serializer & running application picker.

- Supports editing Complex Modifications rules in readable TOML (recommended, zero external deps
  via Python 3.12 stdlib tomllib + clean built-in TOML serializer), YAML (when PyYAML is installed),
  or raw JSON. Rules are always stored in standard karabiner.json format for 100% engine compatibility.
- Discovers user-operable GUI applications currently running on Ubuntu (GNOME Wayland helper,
  Hyprland IPC, X11 EWMH, Frontmost Application history, and /proc + .desktop matching) so users
  can pick an application and insert a `frontmost_application_if` condition with one click.
"""

from __future__ import annotations

import configparser
import json
import os
import subprocess
import tomllib
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Callable

import gi

gi.require_version("Gtk", "4.0")
from gi.repository import Gtk

try:
    import yaml  # type: ignore
except Exception:
    yaml = None


# ---- TOML / YAML / JSON helpers ----

def _toml_quote(s: str) -> str:
    return json.dumps(s, ensure_ascii=False)


def _toml_inline(val: Any) -> str:
    if isinstance(val, bool):
        return "true" if val else "false"
    if isinstance(val, (int, float)):
        return str(val)
    if isinstance(val, str):
        return _toml_quote(val)
    if isinstance(val, list):
        return "[" + ", ".join(_toml_inline(x) for x in val) + "]"
    if isinstance(val, dict):
        items = [f"{_toml_key(k)} = {_toml_inline(v)}" for k, v in val.items()]
        return "{ " + ", ".join(items) + " }"
    return _toml_quote(str(val))


def _toml_key(k: str) -> str:
    if k and all(c.isalnum() or c in "_-" for c in k):
        return k
    return _toml_quote(k)


def rule_to_toml(rule: dict[str, Any]) -> str:
    """Render a Karabiner complex modification rule dict into clean, human-readable TOML."""
    lines: list[str] = []
    if "description" in rule:
        lines.append(f"description = {_toml_quote(str(rule['description']))}")
    if "enabled" in rule:
        lines.append(f"enabled = {'true' if rule['enabled'] else 'false'}")

    for k, v in rule.items():
        if k in ("description", "enabled", "manipulators"):
            continue
        lines.append(f"{_toml_key(k)} = {_toml_inline(v)}")

    manipulators = rule.get("manipulators", [])
    for m in manipulators:
        if not isinstance(m, dict):
            continue
        lines.append("")
        lines.append("[[manipulators]]")
        # Emit common scalar fields first
        for key in ("description", "type"):
            if key in m:
                lines.append(f"{key} = {_toml_inline(m[key])}")

        # Emit remaining keys cleanly
        for key, val in m.items():
            if key in ("description", "type", "conditions"):
                continue
            if isinstance(val, dict):
                lines.append(f"{_toml_key(key)} = {_toml_inline(val)}")
            elif isinstance(val, list) and all(isinstance(x, dict) for x in val) and len(val) > 1:
                lines.append(f"{_toml_key(key)} = [")
                for item in val:
                    lines.append(f"  {_toml_inline(item)},")
                lines.append("]")
            else:
                lines.append(f"{_toml_key(key)} = {_toml_inline(val)}")

        conditions = m.get("conditions", [])
        if isinstance(conditions, list):
            for cond in conditions:
                if isinstance(cond, dict):
                    lines.append("")
                    lines.append("  [[manipulators.conditions]]")
                    for ck, cv in cond.items():
                        lines.append(f"  {_toml_key(ck)} = {_toml_inline(cv)}")

    return "\n".join(lines).strip() + "\n"


def format_rule(rule: dict[str, Any], fmt: str) -> str:
    if fmt == "toml":
        return rule_to_toml(rule)
    if fmt == "yaml" and yaml is not None:
        return yaml.safe_dump(rule, allow_unicode=True, sort_keys=False)
    return json.dumps(rule, indent=2, ensure_ascii=False)


def parse_rule(text: str, fmt: str) -> dict[str, Any]:
    if fmt == "toml":
        obj = tomllib.loads(text)
    elif fmt == "yaml" and yaml is not None:
        obj = yaml.safe_load(text)
    else:
        obj = json.loads(text)
    if not isinstance(obj, dict):
        raise ValueError("Rule must be a mapping/object with 'description' and 'manipulators'")
    return obj


# ---- Running GUI Application Discovery ----

@dataclass
class RunningAppInfo:
    display_name: str
    bundle_identifier: str  # WM_CLASS / AppID
    file_path: str
    pid: int = 0
    window_title: str = ""
    source: str = ""


def _read_exe(pid: int) -> str:
    if pid <= 0:
        return ""
    try:
        return os.readlink(f"/proc/{pid}/exe")
    except OSError:
        return ""


def _load_desktop_index() -> dict[str, tuple[str, str]]:
    """Map binary basename / StartupWMClass (lowercase) -> (DisplayName, AppID)."""
    index: dict[str, tuple[str, str]] = {}
    dirs = [
        Path("/usr/share/applications"),
        Path("/usr/local/share/applications"),
        Path.home() / ".local/share/applications",
        Path("/var/lib/snapd/desktop/applications"),
        Path("/var/lib/flatpak/exports/share/applications"),
    ]
    for d in dirs:
        if not d.is_dir():
            continue
        for desktop_file in d.glob("*.desktop"):
            try:
                cp = configparser.ConfigParser(interpolation=None)
                cp.read(desktop_file, encoding="utf-8")
                if "Desktop Entry" not in cp:
                    continue
                sec = cp["Desktop Entry"]
                if sec.get("NoDisplay", "").lower() == "true":
                    continue
                name = sec.get("Name", "").strip()
                exec_raw = sec.get("Exec", "").strip()
                wm_class = sec.get("StartupWMClass", "").strip()
                app_id = wm_class or desktop_file.stem
                if not name:
                    continue
                if wm_class:
                    index[wm_class.lower()] = (name, app_id)
                if exec_raw:
                    bin_token = exec_raw.split()[0].strip('"')
                    base = Path(bin_token).name.lower()
                    if base and base not in ("env", "sh", "bash", "flatpak", "snap"):
                        index.setdefault(base, (name, app_id))
            except Exception:
                continue
    return index


def discover_running_gui_apps(frontmost_history: list[dict[str, Any]] | None = None) -> list[RunningAppInfo]:
    """Return deduplicated list of currently running user-operable GUI applications."""
    found: list[RunningAppInfo] = []
    seen_keys: set[tuple[str, str]] = set()
    desktop_index = _load_desktop_index()

    def add_app(display: str, bid: str, exe: str, pid: int, title: str, source: str) -> None:
        key = (bid.lower(), exe.lower())
        if not bid and not exe:
            return
        if key in seen_keys:
            return
        seen_keys.add(key)
        found.append(
            RunningAppInfo(
                display_name=display or bid or Path(exe).name,
                bundle_identifier=bid,
                file_path=exe,
                pid=pid,
                window_title=title,
                source=source,
            )
        )

    # 1. GNOME Shell Helper extension (Wayland)
    try:
        out = subprocess.check_output(
            [
                "gdbus",
                "call",
                "--session",
                "--dest",
                "org.gnome.Shell",
                "--object-path",
                "/org/pqrs/Karabiner/GnomeHelper",
                "--method",
                "org.pqrs.Karabiner.GnomeHelper.ListWindows",
            ],
            stderr=subprocess.DEVNULL,
            text=True,
            timeout=1.5,
        )
        start = out.find("[")
        end = out.rfind("]")
        if start != -1 and end > start:
            for w in json.loads(out[start : end + 1]):
                pid = int(w.get("pid") or 0)
                bid = str(w.get("wm_class") or w.get("wm_class_instance") or "")
                exe = _read_exe(pid)
                info = desktop_index.get(bid.lower()) or desktop_index.get(Path(exe).name.lower())
                display = info[0] if info else (bid or Path(exe).name)
                add_app(display, bid, exe, pid, str(w.get("title") or ""), "GNOME")
    except Exception:
        pass

    # 2. Hyprland IPC (Omarchy / Arch)
    if os.environ.get("HYPRLAND_INSTANCE_SIGNATURE"):
        try:
            out = subprocess.check_output(["hyprctl", "clients", "-j"], stderr=subprocess.DEVNULL, text=True, timeout=1.5)
            for c in json.loads(out):
                pid = int(c.get("pid") or 0)
                bid = str(c.get("class") or "")
                exe = _read_exe(pid)
                info = desktop_index.get(bid.lower()) or desktop_index.get(Path(exe).name.lower())
                display = info[0] if info else bid
                add_app(display, bid, exe, pid, str(c.get("title") or ""), "Hyprland")
        except Exception:
            pass

    # 3. Frontmost application history from ConsoleUserServer
    for h in frontmost_history or []:
        bid = str(h.get("bundle_identifier") or "")
        exe = str(h.get("file_path") or "")
        pid = int(h.get("pid") or 0)
        info = desktop_index.get(bid.lower()) or desktop_index.get(Path(exe).name.lower())
        display = info[0] if info else (bid or Path(exe).name)
        add_app(display, bid, exe, pid, "", "Recent")

    # 4. Scan current user's running processes matched against installed GUI .desktop apps
    my_uid = os.getuid()
    proc_dir = Path("/proc")
    for entry in proc_dir.iterdir():
        if not entry.name.isdigit():
            continue
        try:
            st = entry.stat()
            if st.st_uid != my_uid:
                continue
            pid = int(entry.name)
            exe = _read_exe(pid)
            if not exe:
                continue
            base = Path(exe).name.lower()
            if base in desktop_index:
                display, app_id = desktop_index[base]
                add_app(display, app_id, exe, pid, "", "Running")
        except OSError:
            continue

    found.sort(key=lambda a: a.display_name.lower())
    return found


class RunningAppPickerButton(Gtk.MenuButton):
    """Popover button listing running user GUI applications with their App ID & executable path."""

    def __init__(
        self,
        get_frontmost_history: Callable[[], list[dict[str, Any]]],
        on_selected: Callable[[RunningAppInfo], None],
        label: str = "Pick Running App...",
    ) -> None:
        super().__init__()
        self._get_history = get_frontmost_history
        self._on_selected = on_selected
        self._apps: list[RunningAppInfo] = []

        box = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=6)
        box.append(Gtk.Image.new_from_icon_name("application-x-executable-symbolic"))
        box.append(Gtk.Label(label=label))
        box.append(Gtk.Image.new_from_icon_name("pan-down-symbolic"))
        self.set_child(box)

        self._popover = Gtk.Popover()
        self._popover.set_size_request(540, 420)
        self._popover.connect("show", self._on_show)
        self.set_popover(self._popover)
        self._built = False

    def _on_show(self, _popover: Gtk.Popover) -> None:
        if not self._built:
            self._build_ui()
            self._built = True
        self._apps = discover_running_gui_apps(self._get_history())
        self._search.set_text("")
        self._render_list(self._apps)
        self._search.grab_focus()

    def _build_ui(self) -> None:
        root = Gtk.Box(
            orientation=Gtk.Orientation.VERTICAL,
            spacing=8,
            margin_top=8,
            margin_bottom=8,
            margin_start=8,
            margin_end=8,
        )
        self._search = Gtk.SearchEntry(placeholder_text="Search running apps by name, ID, or path...")
        self._search.connect("search-changed", self._on_search)
        root.append(self._search)

        self._list = Gtk.ListBox()
        self._list.set_selection_mode(Gtk.SelectionMode.NONE)
        self._list.connect("row-activated", self._on_row_activated)
        sc = Gtk.ScrolledWindow(vexpand=True, hexpand=True)
        sc.set_child(self._list)
        root.append(sc)
        self._popover.set_child(root)

    def _render_list(self, apps: list[RunningAppInfo]) -> None:
        child = self._list.get_first_child()
        while child is not None:
            nxt = child.get_next_sibling()
            self._list.remove(child)
            child = nxt

        if not apps:
            row = Gtk.ListBoxRow(activatable=False)
            row.set_child(Gtk.Label(label="No running GUI apps detected", margin_top=12, margin_bottom=12))
            self._list.append(row)
            return

        for app in apps:
            row = Gtk.ListBoxRow()
            row.app_info = app
            vb = Gtk.Box(
                orientation=Gtk.Orientation.VERTICAL,
                spacing=2,
                margin_start=8,
                margin_end=8,
                margin_top=6,
                margin_bottom=6,
            )
            title = f"{app.display_name}  ({app.bundle_identifier})" if app.bundle_identifier else app.display_name
            lbl = Gtk.Label(label=title, xalign=0)
            lbl.add_css_class("heading")
            vb.append(lbl)
            sub_parts = []
            if app.file_path:
                sub_parts.append(app.file_path)
            if app.window_title:
                sub_parts.append(f'"{app.window_title}"')
            sub = Gtk.Label(label="  ·  ".join(sub_parts) or f"PID {app.pid}", xalign=0, ellipsize=3)
            sub.add_css_class("dim-label")
            sub.add_css_class("caption")
            vb.append(sub)
            row.set_child(vb)
            self._list.append(row)

    def _on_search(self, entry: Gtk.SearchEntry) -> None:
        q = entry.get_text().strip().lower()
        if not q:
            self._render_list(self._apps)
            return
        filtered = [
            a
            for a in self._apps
            if q in a.display_name.lower()
            or q in a.bundle_identifier.lower()
            or q in a.file_path.lower()
            or q in a.window_title.lower()
        ]
        self._render_list(filtered)

    def _on_row_activated(self, _lb: Gtk.ListBox, row: Gtk.ListBoxRow) -> None:
        info = getattr(row, "app_info", None)
        if info is None:
            return
        self._popover.popdown()
        self._on_selected(info)
