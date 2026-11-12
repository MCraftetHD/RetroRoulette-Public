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

std::optional<std::string> patchRunnerWindowVisibility(std::string_view source) {
    constexpr std::string_view functionAnchor = "static void tcp_window_size(int id, const char *line)\n{";
    constexpr std::string_view registrationAnchor =
        "    cyc_tcp_register(\"window_size\", \"resize the window (Fit follows its drawable): w, h\", tcp_window_size);";
    constexpr std::string_view visibilityFunction =
        "static void tcp_window_visible(int id, const char *line)\n"
        "{\n"
        "    bool visible = false;\n"
        "    if (!cyc_tcp_bool(line, \"visible\", &visible)) {\n"
        "        cyc_tcp_err(id, \"window_visible: visible true|false\");\n"
        "        return;\n"
        "    }\n"
        "    s_hidden = !visible;\n"
        "    if (visible) {\n"
        "        SDL_ShowWindow(s_win);\n"
        "        SDL_RaiseWindow(s_win);\n"
        "    } else {\n"
        "        SDL_HideWindow(s_win);\n"
        "    }\n"
        "    cyc_tcp_ok(id, NULL);\n"
        "}\n\n";
    constexpr std::string_view visibilityRegistration =
        "\n    cyc_tcp_register(\"window_visible\", \"show/hide the native window: visible true|false\", tcp_window_visible);";

    const std::size_t functionAt = source.find(functionAnchor);
    const std::size_t registrationAt = source.find(registrationAnchor);
    if (functionAt == std::string_view::npos || registrationAt == std::string_view::npos ||
        source.find(functionAnchor, functionAt + functionAnchor.size()) != std::string_view::npos ||
        source.find(registrationAnchor, registrationAt + registrationAnchor.size()) != std::string_view::npos)
        return std::nullopt;

    std::string patched(source);
    patched.insert(functionAt, visibilityFunction.data(), visibilityFunction.size());
    const std::size_t updatedRegistrationAt = patched.find(registrationAnchor);
    patched.insert(updatedRegistrationAt + registrationAnchor.size(),
                    visibilityRegistration.data(), visibilityRegistration.size());
    return patched;
}
} // namespace rr
