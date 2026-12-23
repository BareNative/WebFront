#pragma once

// Pinned developer distribution. Regenerate with wf run build <directory> --refresh-bootstrap.
#include <string_view>

namespace webfront::developer::release {
inline constexpr std::string_view version{"1.5.1"};
inline constexpr std::string_view environment{"https://dist.webfront.fr/developer/1.5.1/environment.tgz"};
inline constexpr std::string_view integrity{"sha512-V77Ix4AVwJ/M5s8Ji4ZI+TcHms53w9t3p3RSmj/4oIjADPcG3I9tnnILNYTXD7FfzJ5m5gN3qonlAh1TY4mf8g=="};
} // namespace webfront::developer::release
