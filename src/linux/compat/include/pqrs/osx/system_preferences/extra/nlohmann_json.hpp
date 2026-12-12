#pragma once

#include <pqrs/json.hpp>
#include <pqrs/osx/system_preferences.hpp>

namespace pqrs::osx::system_preferences {
inline void to_json(nlohmann::json& j, const properties& p) {
  j = nlohmann::json{
      {"use_fkeys_as_standard_function_keys", p.get_use_fkeys_as_standard_function_keys()},
      {"scroll_direction_is_natural", p.get_scroll_direction_is_natural()},
  };
}

inline void from_json(const nlohmann::json& j, properties& p) {
  json::requires_object(j, "json");

  for (const auto& [key, value] : j.items()) {
    if (key == "use_fkeys_as_standard_function_keys") {
      json::requires_boolean(value, "`" + key + "`");
      p.set_use_fkeys_as_standard_function_keys(value.get<bool>());
    } else if (key == "scroll_direction_is_natural") {
      json::requires_boolean(value, "`" + key + "`");
      p.set_scroll_direction_is_natural(value.get<bool>());
    } else {
      throw json::unmarshal_error("unknown key: `" + key + "`");
    }
  }
}
} // namespace pqrs::osx::system_preferences
