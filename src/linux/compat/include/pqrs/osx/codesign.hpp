#pragma once

// Linux compatibility shim for pqrs::osx::codesign (Linux uses SO_PEERCRED UID verification)

#include <optional>
#include <string>
#include <sys/types.h>
#include <type_safe/strong_typedef.hpp>
#include <vector>

namespace pqrs::osx::codesign {
struct team_id : type_safe::strong_typedef<team_id, std::string>,
                 type_safe::strong_typedef_op::equality_comparison<team_id> {
  using strong_typedef::strong_typedef;
};

enum class anchor_type {
  apple_generic,
};

struct signing_requirement_parameters final {
  anchor_type anchor{anchor_type::apple_generic};
  pqrs::osx::codesign::team_id team_id{""};
  std::string identifier;
};

class signing_information final {
public:
  [[nodiscard]] std::optional<team_id> get_verified_team_id() const {
    return std::nullopt;
  }
};

inline signing_information get_signing_information_of_process(pid_t) {
  return signing_information{};
}

inline std::optional<std::string> make_or_signing_requirement(const std::vector<signing_requirement_parameters>&) {
  return std::nullopt;
}
} // namespace pqrs::osx::codesign
