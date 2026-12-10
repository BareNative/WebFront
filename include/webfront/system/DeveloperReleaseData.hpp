#pragma once

// Pinned developer distribution. Regenerate with wf run build <directory> --refresh-bootstrap.
#include <string_view>

namespace webfront::developer::release {
inline constexpr std::string_view version{"1.5.0"};
inline constexpr std::string_view environment{"https://dist.webfront.fr/developer/1.5.0/environment.tgz"};
inline constexpr std::string_view integrity{"sha512-XB4YGiDxTwVJU02VBSAIbwC2TOdHQxHtYv0JthJvlEWRuwNYvoCtjJC3ozgFjTnyx6eYvb7NFim5WwvjtXQ6jg=="};
} // namespace webfront::developer::release
