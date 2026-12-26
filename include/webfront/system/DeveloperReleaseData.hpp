#pragma once

// Pinned developer distribution. Regenerate with wf run build <directory> --refresh-bootstrap.
#include <string_view>

namespace webfront::developer::release {
inline constexpr std::string_view version{"1.7.1"};
inline constexpr std::string_view environment{"https://dist.webfront.fr/developer/1.7.1/environment.tgz"};
inline constexpr std::string_view integrity{"sha512-SLrLsadHarZ9TBZV9gRv7eE33I9CSQvwdJr68o+twsY0l6ugvsTfaoBhLS7q5Gatj/FceBrUqRLMV+J0c1BX3g=="};
} // namespace webfront::developer::release
