#pragma once

// Pinned developer distribution. Regenerate with wf run build <directory> --refresh-bootstrap.
#include <string_view>

namespace webfront::developer::release {
inline constexpr std::string_view version{"1.4.0"};
inline constexpr std::string_view environment{"https://dist.webfront.fr/developer/1.4.0/environment.tgz"};
inline constexpr std::string_view integrity{"sha512-mDUxLb4a4GqUDmMEZHnkV96qAAIH04U11oPdD1KvfGOQI35zI6X5IKE3gRpEj2xJls4fxqq3ww0G7FAn0YNGtA=="};
} // namespace webfront::developer::release
