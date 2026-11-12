#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace rr {
// Remove the window host's unconditional fast-forward audio drop while leaving
// its bounded SDL queue policy intact. Returns nullopt for unknown source text.
std::optional<std::string> patchFastForwardAudio(std::string_view source);
// Add a TCP command to reveal a runner window after a hidden startup sequence.
std::optional<std::string> patchRunnerWindowVisibility(std::string_view source);
} // namespace rr
