#pragma once

// Bidirectional mapping between Linux evdev key/button codes and USB HID Usage Page/Usage pairs.

#include <cstdint>
#include <linux/input-event-codes.h>
#include <optional>
#include <pqrs/hid.hpp>
#include <pqrs/karabiner/driverkit/virtual_hid_device_driver.hpp>
#include <unordered_map>
#include <vector>

namespace krbn::linux_hid {

class evdev_hid_mapping final {
public:
  struct entry {
    uint16_t evdev_code;
    pqrs::hid::usage_page::value_t usage_page;
    pqrs::hid::usage::value_t usage;
  };

  static const std::vector<entry>& table() {
    namespace up = pqrs::hid::usage_page;
    namespace kb = pqrs::hid::usage::keyboard_or_keypad;
    namespace cs = pqrs::hid::usage::consumer;
    namespace gd = pqrs::hid::usage::generic_desktop;
    namespace bt = pqrs::hid::usage::button;

    static const std::vector<entry> kTable = {
        // Letters
        {KEY_A, up::keyboard_or_keypad, kb::keyboard_a},
        {KEY_B, up::keyboard_or_keypad, kb::keyboard_b},
        {KEY_C, up::keyboard_or_keypad, kb::keyboard_c},
        {KEY_D, up::keyboard_or_keypad, kb::keyboard_d},
        {KEY_E, up::keyboard_or_keypad, kb::keyboard_e},
        {KEY_F, up::keyboard_or_keypad, kb::keyboard_f},
        {KEY_G, up::keyboard_or_keypad, kb::keyboard_g},
        {KEY_H, up::keyboard_or_keypad, kb::keyboard_h},
        {KEY_I, up::keyboard_or_keypad, kb::keyboard_i},
        {KEY_J, up::keyboard_or_keypad, kb::keyboard_j},
        {KEY_K, up::keyboard_or_keypad, kb::keyboard_k},
        {KEY_L, up::keyboard_or_keypad, kb::keyboard_l},
        {KEY_M, up::keyboard_or_keypad, kb::keyboard_m},
        {KEY_N, up::keyboard_or_keypad, kb::keyboard_n},
        {KEY_O, up::keyboard_or_keypad, kb::keyboard_o},
        {KEY_P, up::keyboard_or_keypad, kb::keyboard_p},
        {KEY_Q, up::keyboard_or_keypad, kb::keyboard_q},
        {KEY_R, up::keyboard_or_keypad, kb::keyboard_r},
        {KEY_S, up::keyboard_or_keypad, kb::keyboard_s},
        {KEY_T, up::keyboard_or_keypad, kb::keyboard_t},
        {KEY_U, up::keyboard_or_keypad, kb::keyboard_u},
        {KEY_V, up::keyboard_or_keypad, kb::keyboard_v},
        {KEY_W, up::keyboard_or_keypad, kb::keyboard_w},
        {KEY_X, up::keyboard_or_keypad, kb::keyboard_x},
        {KEY_Y, up::keyboard_or_keypad, kb::keyboard_y},
        {KEY_Z, up::keyboard_or_keypad, kb::keyboard_z},

        // Numbers
        {KEY_1, up::keyboard_or_keypad, kb::keyboard_1},
        {KEY_2, up::keyboard_or_keypad, kb::keyboard_2},
        {KEY_3, up::keyboard_or_keypad, kb::keyboard_3},
        {KEY_4, up::keyboard_or_keypad, kb::keyboard_4},
        {KEY_5, up::keyboard_or_keypad, kb::keyboard_5},
        {KEY_6, up::keyboard_or_keypad, kb::keyboard_6},
        {KEY_7, up::keyboard_or_keypad, kb::keyboard_7},
        {KEY_8, up::keyboard_or_keypad, kb::keyboard_8},
        {KEY_9, up::keyboard_or_keypad, kb::keyboard_9},
        {KEY_0, up::keyboard_or_keypad, kb::keyboard_0},

        // Controls & Symbols
        {KEY_ENTER, up::keyboard_or_keypad, kb::keyboard_return_or_enter},
        {KEY_ESC, up::keyboard_or_keypad, kb::keyboard_escape},
        {KEY_BACKSPACE, up::keyboard_or_keypad, kb::keyboard_delete_or_backspace},
        {KEY_TAB, up::keyboard_or_keypad, kb::keyboard_tab},
        {KEY_SPACE, up::keyboard_or_keypad, kb::keyboard_spacebar},
        {KEY_MINUS, up::keyboard_or_keypad, kb::keyboard_hyphen},
        {KEY_EQUAL, up::keyboard_or_keypad, kb::keyboard_equal_sign},
        {KEY_LEFTBRACE, up::keyboard_or_keypad, kb::keyboard_open_bracket},
        {KEY_RIGHTBRACE, up::keyboard_or_keypad, kb::keyboard_close_bracket},
        {KEY_BACKSLASH, up::keyboard_or_keypad, kb::keyboard_backslash},
        {KEY_SEMICOLON, up::keyboard_or_keypad, kb::keyboard_semicolon},
        {KEY_APOSTROPHE, up::keyboard_or_keypad, kb::keyboard_quote},
        {KEY_GRAVE, up::keyboard_or_keypad, kb::keyboard_grave_accent_and_tilde},
        {KEY_COMMA, up::keyboard_or_keypad, kb::keyboard_comma},
        {KEY_DOT, up::keyboard_or_keypad, kb::keyboard_period},
        {KEY_SLASH, up::keyboard_or_keypad, kb::keyboard_slash},
        {KEY_CAPSLOCK, up::keyboard_or_keypad, kb::keyboard_caps_lock},

        // Function keys F1-F24
        {KEY_F1, up::keyboard_or_keypad, kb::keyboard_f1},
        {KEY_F2, up::keyboard_or_keypad, kb::keyboard_f2},
        {KEY_F3, up::keyboard_or_keypad, kb::keyboard_f3},
        {KEY_F4, up::keyboard_or_keypad, kb::keyboard_f4},
        {KEY_F5, up::keyboard_or_keypad, kb::keyboard_f5},
        {KEY_F6, up::keyboard_or_keypad, kb::keyboard_f6},
        {KEY_F7, up::keyboard_or_keypad, kb::keyboard_f7},
        {KEY_F8, up::keyboard_or_keypad, kb::keyboard_f8},
        {KEY_F9, up::keyboard_or_keypad, kb::keyboard_f9},
        {KEY_F10, up::keyboard_or_keypad, kb::keyboard_f10},
        {KEY_F11, up::keyboard_or_keypad, kb::keyboard_f11},
        {KEY_F12, up::keyboard_or_keypad, kb::keyboard_f12},
        {KEY_F13, up::keyboard_or_keypad, kb::keyboard_f13},
        {KEY_F14, up::keyboard_or_keypad, kb::keyboard_f14},
        {KEY_F15, up::keyboard_or_keypad, kb::keyboard_f15},
        {KEY_F16, up::keyboard_or_keypad, kb::keyboard_f16},
        {KEY_F17, up::keyboard_or_keypad, kb::keyboard_f17},
        {KEY_F18, up::keyboard_or_keypad, kb::keyboard_f18},
        {KEY_F19, up::keyboard_or_keypad, kb::keyboard_f19},
        {KEY_F20, up::keyboard_or_keypad, kb::keyboard_f20},
        {KEY_F21, up::keyboard_or_keypad, kb::keyboard_f21},
        {KEY_F22, up::keyboard_or_keypad, kb::keyboard_f22},
        {KEY_F23, up::keyboard_or_keypad, kb::keyboard_f23},
        {KEY_F24, up::keyboard_or_keypad, kb::keyboard_f24},

        // Navigation
        {KEY_SYSRQ, up::keyboard_or_keypad, kb::keyboard_print_screen},
        {KEY_SCROLLLOCK, up::keyboard_or_keypad, kb::keyboard_scroll_lock},
        {KEY_PAUSE, up::keyboard_or_keypad, kb::keyboard_pause},
        {KEY_INSERT, up::keyboard_or_keypad, kb::keyboard_insert},
        {KEY_HOME, up::keyboard_or_keypad, kb::keyboard_home},
        {KEY_PAGEUP, up::keyboard_or_keypad, kb::keyboard_page_up},
        {KEY_DELETE, up::keyboard_or_keypad, kb::keyboard_delete_forward},
        {KEY_END, up::keyboard_or_keypad, kb::keyboard_end},
        {KEY_PAGEDOWN, up::keyboard_or_keypad, kb::keyboard_page_down},
        {KEY_RIGHT, up::keyboard_or_keypad, kb::keyboard_right_arrow},
        {KEY_LEFT, up::keyboard_or_keypad, kb::keyboard_left_arrow},
        {KEY_DOWN, up::keyboard_or_keypad, kb::keyboard_down_arrow},
        {KEY_UP, up::keyboard_or_keypad, kb::keyboard_up_arrow},

        // Keypad
        {KEY_NUMLOCK, up::keyboard_or_keypad, kb::keypad_num_lock},
        {KEY_KPSLASH, up::keyboard_or_keypad, kb::keypad_slash},
        {KEY_KPASTERISK, up::keyboard_or_keypad, kb::keypad_asterisk},
        {KEY_KPMINUS, up::keyboard_or_keypad, kb::keypad_hyphen},
        {KEY_KPPLUS, up::keyboard_or_keypad, kb::keypad_plus},
        {KEY_KPENTER, up::keyboard_or_keypad, kb::keypad_enter},
        {KEY_KP1, up::keyboard_or_keypad, kb::keypad_1},
        {KEY_KP2, up::keyboard_or_keypad, kb::keypad_2},
        {KEY_KP3, up::keyboard_or_keypad, kb::keypad_3},
        {KEY_KP4, up::keyboard_or_keypad, kb::keypad_4},
        {KEY_KP5, up::keyboard_or_keypad, kb::keypad_5},
        {KEY_KP6, up::keyboard_or_keypad, kb::keypad_6},
        {KEY_KP7, up::keyboard_or_keypad, kb::keypad_7},
        {KEY_KP8, up::keyboard_or_keypad, kb::keypad_8},
        {KEY_KP9, up::keyboard_or_keypad, kb::keypad_9},
        {KEY_KP0, up::keyboard_or_keypad, kb::keypad_0},
        {KEY_KPDOT, up::keyboard_or_keypad, kb::keypad_period},
        {KEY_KPEQUAL, up::keyboard_or_keypad, kb::keypad_equal_sign},
        {KEY_KPCOMMA, up::keyboard_or_keypad, kb::keypad_comma},

        // International & Application keys
        {KEY_102ND, up::keyboard_or_keypad, kb::keyboard_non_us_backslash},
        {KEY_COMPOSE, up::keyboard_or_keypad, kb::keyboard_application},
        {KEY_POWER, up::keyboard_or_keypad, kb::keyboard_power},
        {KEY_RO, up::keyboard_or_keypad, kb::keyboard_international1},
        {KEY_KATAKANAHIRAGANA, up::keyboard_or_keypad, kb::keyboard_international2},
        {KEY_YEN, up::keyboard_or_keypad, kb::keyboard_international3},
        {KEY_HENKAN, up::keyboard_or_keypad, kb::keyboard_international4},
        {KEY_MUHENKAN, up::keyboard_or_keypad, kb::keyboard_international5},
        {KEY_KPJPCOMMA, up::keyboard_or_keypad, kb::keyboard_international6},
        {KEY_HANGEUL, up::keyboard_or_keypad, kb::keyboard_lang1},
        {KEY_HANJA, up::keyboard_or_keypad, kb::keyboard_lang2},
        {KEY_KATAKANA, up::keyboard_or_keypad, kb::keyboard_lang3},
        {KEY_HIRAGANA, up::keyboard_or_keypad, kb::keyboard_lang4},
        {KEY_ZENKAKUHANKAKU, up::keyboard_or_keypad, kb::keyboard_lang5},

        // Modifiers
        {KEY_LEFTCTRL, up::keyboard_or_keypad, kb::keyboard_left_control},
        {KEY_LEFTSHIFT, up::keyboard_or_keypad, kb::keyboard_left_shift},
        {KEY_LEFTALT, up::keyboard_or_keypad, kb::keyboard_left_alt},
        {KEY_LEFTMETA, up::keyboard_or_keypad, kb::keyboard_left_gui},
        {KEY_RIGHTCTRL, up::keyboard_or_keypad, kb::keyboard_right_control},
        {KEY_RIGHTSHIFT, up::keyboard_or_keypad, kb::keyboard_right_shift},
        {KEY_RIGHTALT, up::keyboard_or_keypad, kb::keyboard_right_alt},
        {KEY_RIGHTMETA, up::keyboard_or_keypad, kb::keyboard_right_gui},

        // Fn key (mapped to apple_vendor_top_case::keyboard_fn so fn_function_keys work seamlessly)
        {KEY_FN, up::apple_vendor_top_case, pqrs::hid::usage::apple_vendor_top_case::keyboard_fn},

        // Consumer / Media keys
        {KEY_MUTE, up::consumer, cs::mute},
        {KEY_VOLUMEUP, up::consumer, cs::volume_increment},
        {KEY_VOLUMEDOWN, up::consumer, cs::volume_decrement},
        {KEY_PLAYPAUSE, up::consumer, cs::play_or_pause},
        {KEY_NEXTSONG, up::consumer, cs::scan_next_track},
        {KEY_PREVIOUSSONG, up::consumer, cs::scan_previous_track},
        {KEY_STOPCD, up::consumer, cs::stop},
        {KEY_FASTFORWARD, up::consumer, cs::fast_forward},
        {KEY_REWIND, up::consumer, cs::rewind},
        {KEY_EJECTCD, up::consumer, cs::eject},
        {KEY_BRIGHTNESSUP, up::consumer, cs::display_brightness_increment},
        {KEY_BRIGHTNESSDOWN, up::consumer, cs::display_brightness_decrement},
        {KEY_KBDILLUMUP, up::apple_vendor_top_case, pqrs::hid::usage::apple_vendor_top_case::illumination_up},
        {KEY_KBDILLUMDOWN, up::apple_vendor_top_case, pqrs::hid::usage::apple_vendor_top_case::illumination_down},
        {KEY_CALC, up::consumer, cs::al_local_machine_browser},
        {KEY_WWW, up::consumer, cs::al_internet_browser},
        {KEY_BACK, up::consumer, cs::ac_back},
        {KEY_FORWARD, up::consumer, cs::ac_forward},
        {KEY_REFRESH, up::consumer, cs::ac_refresh},
        {KEY_SEARCH, up::consumer, cs::ac_search},
        {KEY_HOMEPAGE, up::consumer, cs::ac_home},
        {KEY_MAIL, up::consumer, cs::al_email_reader},
        {KEY_COFFEE, up::consumer, cs::al_terminal_lock_or_screensaver},
        {KEY_SLEEP, up::generic_desktop, gd::system_sleep},

        // Mouse & Pointing buttons (BTN_MOUSE = 0x110 .. 0x11f, up to 16 mouse buttons in Linux input.h)
        {BTN_LEFT, up::button, bt::button_1},
        {BTN_RIGHT, up::button, bt::button_2},
        {BTN_MIDDLE, up::button, bt::button_3},
        {BTN_SIDE, up::button, bt::button_4},
        {BTN_EXTRA, up::button, bt::button_5},
        {BTN_FORWARD, up::button, bt::button_6},
        {BTN_BACK, up::button, bt::button_7},
        {BTN_TASK, up::button, bt::button_8},
        {0x118, up::button, bt::button_9},
        {0x119, up::button, bt::button_10},
        {0x11a, up::button, bt::button_11},
        {0x11b, up::button, bt::button_12},
        {0x11c, up::button, bt::button_13},
        {0x11d, up::button, bt::button_14},
        {0x11e, up::button, bt::button_15},
        {0x11f, up::button, bt::button_16},

        // Gamepad buttons (mapped to button_1..button_16 when on gamepad)
        {BTN_SOUTH, up::button, bt::button_1},
        {BTN_EAST, up::button, bt::button_2},
        {BTN_NORTH, up::button, bt::button_3},
        {BTN_WEST, up::button, bt::button_4},
        {BTN_TL, up::button, bt::button_5},
        {BTN_TR, up::button, bt::button_6},
        {BTN_TL2, up::button, bt::button_7},
        {BTN_TR2, up::button, bt::button_8},
        {BTN_SELECT, up::button, bt::button_9},
        {BTN_START, up::button, bt::button_10},
        {BTN_MODE, up::button, bt::button_11},
        {BTN_THUMBL, up::button, bt::button_12},
        {BTN_THUMBR, up::button, bt::button_13},
    };
    return kTable;
  }

  static std::optional<pqrs::hid::usage_pair> evdev_to_hid(uint16_t code) {
    static const auto map = [] {
      std::unordered_map<uint16_t, pqrs::hid::usage_pair> m;
      for (const auto& e : table()) {
        m.emplace(e.evdev_code, pqrs::hid::usage_pair(e.usage_page, e.usage));
      }
      return m;
    }();

    if (auto it = map.find(code); it != map.end()) {
      return it->second;
    }
    return std::nullopt;
  }

  static std::optional<uint16_t> hid_to_evdev(pqrs::hid::usage_page::value_t usage_page,
                                              pqrs::hid::usage::value_t usage) {
    static const auto map = [] {
      std::unordered_map<pqrs::hid::usage_pair, uint16_t> m;
      for (const auto& e : table()) {
        // First entry wins (so mouse BTN_LEFT..BTN_TASK take priority over gamepad BTN_SOUTH.. for button_1..8)
        m.emplace(pqrs::hid::usage_pair(e.usage_page, e.usage), e.evdev_code);
      }
      // Also map apple_vendor_keyboard::function to KEY_FN
      m.emplace(pqrs::hid::usage_pair(pqrs::hid::usage_page::apple_vendor_keyboard,
                                      pqrs::hid::usage::apple_vendor_keyboard::function),
                KEY_FN);
      return m;
    }();

    if (auto it = map.find(pqrs::hid::usage_pair(usage_page, usage)); it != map.end()) {
      return it->second;
    }
    return std::nullopt;
  }

  static std::optional<uint16_t> modifier_to_evdev(
      pqrs::karabiner::driverkit::virtual_hid_device_driver::hid_report::modifier m) {
    using mod = pqrs::karabiner::driverkit::virtual_hid_device_driver::hid_report::modifier;
    switch (m) {
      case mod::left_control:
        return KEY_LEFTCTRL;
      case mod::left_shift:
        return KEY_LEFTSHIFT;
      case mod::left_option:
        return KEY_LEFTALT;
      case mod::left_command:
        return KEY_LEFTMETA;
      case mod::right_control:
        return KEY_RIGHTCTRL;
      case mod::right_shift:
        return KEY_RIGHTSHIFT;
      case mod::right_option:
        return KEY_RIGHTALT;
      case mod::right_command:
        return KEY_RIGHTMETA;
    }
    return std::nullopt;
  }

  static std::optional<uint16_t> pointing_button_to_evdev(uint8_t button_index) {
    if (button_index >= 1 && button_index <= 16) {
      return static_cast<uint16_t>(BTN_MOUSE + (button_index - 1));
    }
    return std::nullopt;
  }
};

} // namespace krbn::linux_hid
