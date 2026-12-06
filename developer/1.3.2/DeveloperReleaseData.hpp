#pragma once

// Pinned developer distribution. Regenerate with wf run build <directory> --refresh-bootstrap.
#include <string_view>

namespace webfront::developer::release {
inline constexpr std::string_view version{"1.3.2"};
inline constexpr std::string_view environment{"https://dist.webfront.fr/developer/1.3.2/environment.tgz"};
inline constexpr std::string_view integrity{"sha512-9xaf5CuHKMcg1brAUU6WcjhjK/BqntUzXecEsXAdPKBSCj1S/2pUg7xrdbIElDkET1UGRKtTa8Co5PxpEW9cwA=="};
} // namespace webfront::developer::release
