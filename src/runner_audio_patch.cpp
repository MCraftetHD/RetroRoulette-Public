#include "runner_audio_patch.hpp"

namespace rr {
std::optional<std::string> patchFastForwardAudio(std::string_view source) {
    constexpr std::string_view original =
        "if (replay || !dev || fast || open || inactive || !s_set.audio_enabled || "
        "SDL_GetQueuedAudioSize(dev) >= (Uint32)(have.freq / 10) * 2)";
    constexpr std::string_view replacement =
        "/* Keep sound during fast-forward; the 100 ms queue cap below bounds latency. */\n"
        "            if (replay || !dev || open || inactive || !s_set.audio_enabled || "
        "SDL_GetQueuedAudioSize(dev) >= (Uint32)(have.freq / 10) * 2)";
    const std::size_t first = source.find(original);
    if (first == std::string_view::npos || source.find(original, first + original.size()) != std::string_view::npos)
        return std::nullopt;
    std::string patched(source);
    patched.replace(first, original.size(), replacement);
    return patched;
}
} // namespace rr
