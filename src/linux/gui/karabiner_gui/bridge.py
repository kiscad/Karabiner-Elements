"""Python ctypes wrapper for libkarabiner_gui_bridge.so and localization loader."""

from __future__ import annotations

import ctypes
import json
import locale
import os
from pathlib import Path
from typing import Any


def _find_bridge_library() -> Path:
    candidates = [
        Path(os.environ.get("KARABINER_BRIDGE_LIB", "")),
        Path("/usr/lib/karabiner-elements/libkarabiner_gui_bridge.so"),
        Path("/usr/lib/x86_64-linux-gnu/karabiner-elements/libkarabiner_gui_bridge.so"),
        Path("/usr/lib/aarch64-linux-gnu/karabiner-elements/libkarabiner_gui_bridge.so"),
        Path("/usr/local/lib/karabiner-elements/libkarabiner_gui_bridge.so"),
        Path(__file__).resolve().parents[4] / "build" / "libkarabiner_gui_bridge.so",
    ]
    for p in Path("/usr/lib").glob("*/karabiner-elements/libkarabiner_gui_bridge.so"):
        candidates.append(p)
    for c in candidates:
        if c and c.is_file():
            return c
    raise FileNotFoundError("libkarabiner_gui_bridge.so not found")


def _find_data_dir() -> Path:
    candidates = [
        Path(os.environ.get("KARABINER_DATA_DIR", "")),
        Path("/usr/share/karabiner-elements"),
        Path("/usr/local/share/karabiner-elements"),
        Path(__file__).resolve().parents[4],
    ]
    for c in candidates:
        if c and (c / "localization").is_dir():
            return c
        if c and (c / "src" / "apps" / "localization" / "Resources").is_dir():
            return c
    return Path("/usr/share/karabiner-elements")


class KarabinerBridge:
    def __init__(self) -> None:
        self._lib = ctypes.CDLL(str(_find_bridge_library()))
        self._lib.krbn_bridge_free_string.argtypes = [ctypes.c_void_p]
        self._lib.krbn_bridge_version.restype = ctypes.c_char_p

        for fn_name in [
            "krbn_bridge_get_user_config_path",
            "krbn_bridge_get_user_assets_dir",
            "krbn_bridge_load_configuration_json",
            "krbn_bridge_get_connected_devices_json",
            "krbn_bridge_get_manipulator_environment_json",
            "krbn_bridge_get_frontmost_application_history_json",
            "krbn_bridge_get_services_status_json",
        ]:
            fn = getattr(self._lib, fn_name)
            fn.restype = ctypes.c_void_p

        for fn_name in ["krbn_bridge_save_configuration_json", "krbn_bridge_eval_js_rule"]:
            fn = getattr(self._lib, fn_name)
            fn.argtypes = [ctypes.c_char_p]
            fn.restype = ctypes.c_void_p

    def _call_str(self, fn_name: str, *args: bytes) -> str:
        ptr = getattr(self._lib, fn_name)(*args)
        if not ptr:
            return ""
        try:
            return ctypes.string_at(ptr).decode("utf-8", errors="replace")
        finally:
            self._lib.krbn_bridge_free_string(ptr)

    def version(self) -> str:
        return self._lib.krbn_bridge_version().decode("utf-8")

    def user_config_path(self) -> str:
        return self._call_str("krbn_bridge_get_user_config_path")

    def user_assets_dir(self) -> str:
        return self._call_str("krbn_bridge_get_user_assets_dir")

    def load_configuration(self) -> dict[str, Any]:
        return json.loads(self._call_str("krbn_bridge_load_configuration_json") or "{}")

    def save_configuration(self, config: dict[str, Any]) -> dict[str, Any]:
        raw = json.dumps(config, indent=4).encode("utf-8")
        return json.loads(self._call_str("krbn_bridge_save_configuration_json", raw) or "{}")

    def eval_js_rule(self, code: str) -> dict[str, Any]:
        return json.loads(self._call_str("krbn_bridge_eval_js_rule", code.encode("utf-8")) or "{}")

    def connected_devices(self) -> list[dict[str, Any]]:
        return json.loads(self._call_str("krbn_bridge_get_connected_devices_json") or "[]")

    def manipulator_environment(self) -> dict[str, Any]:
        return json.loads(self._call_str("krbn_bridge_get_manipulator_environment_json") or "{}")

    def frontmost_application_history(self) -> list[dict[str, Any]]:
        return json.loads(self._call_str("krbn_bridge_get_frontmost_application_history_json") or "[]")

    def services_status(self) -> dict[str, bool]:
        return json.loads(self._call_str("krbn_bridge_get_services_status_json") or "{}")

    def clear_user_variables(self) -> None:
        self._lib.krbn_bridge_clear_user_variables()

    def restart_services(self) -> None:
        self._lib.krbn_bridge_restart_services()


class Localization:
    def __init__(self, language: str = "auto") -> None:
        self._strings: dict[str, dict[str, str]] = {}
        self.language = self._resolve_language(language)
        self._load_all()

    @staticmethod
    def _resolve_language(lang: str) -> str:
        if lang and lang != "auto":
            return lang
        sys_lang = (locale.getlocale()[0] or os.environ.get("LANG", "en")).lower()
        if sys_lang.startswith("zh"):
            return "zh-Hans"
        if sys_lang.startswith("ja"):
            return "ja"
        if sys_lang.startswith("ru"):
            return "ru"
        return "en"

    def _load_all(self) -> None:
        base = _find_data_dir()
        loc_dir = base / "localization"
        if not loc_dir.is_dir():
            loc_dir = base / "src" / "apps" / "localization" / "Resources"
        if not loc_dir.is_dir():
            return
        for json_file in loc_dir.rglob("*.json"):
            try:
                data = json.loads(json_file.read_text(encoding="utf-8"))
                if isinstance(data, dict):
                    self._strings.update(data)
            except Exception:
                pass

    def t(self, key: str, fallback: str | None = None) -> str:
        entry = self._strings.get(key)
        if isinstance(entry, dict):
            return entry.get(self.language) or entry.get("en") or fallback or key
        return fallback or key


def load_simple_modifications_catalog() -> list[dict[str, Any]]:
    base = _find_data_dir()
    for p in [
        base / "simple_modifications.json",
        base / "src" / "apps" / "SettingsWindow" / "Resources" / "simple_modifications.json",
    ]:
        if p.is_file():
            try:
                return json.loads(p.read_text(encoding="utf-8"))
            except Exception:
                pass
    return []
