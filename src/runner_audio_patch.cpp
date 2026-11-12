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

std::optional<std::string> patchRunnerVisualHold(std::string_view source) {
    constexpr std::string_view functionAnchor = "static void tcp_window_size(int id, const char *line)\n{";
    constexpr std::string_view registrationAnchor =
        "    cyc_tcp_register(\"window_size\", \"resize the window (Fit follows its drawable): w, h\", tcp_window_size);";
    constexpr std::string_view pictureAnchor =
        "    if(!gpu_texture)pic=picture(&w,&h);\n#ifdef CYC_WITH_RECOMP_UI";
    constexpr std::string_view holdFunction =
        "static bool s_visual_hold;\n"
        "static uint32_t *s_visual_hold_pixels;\n"
        "static size_t s_visual_hold_capacity;\n"
        "static unsigned s_visual_hold_frames;\n"
        "static int s_visual_hold_w, s_visual_hold_h;\n\n"
        "static void tcp_visual_hold(int id, const char *line)\n"
        "{\n"
        "    bool hold = false;\n"
        "    long frames = 0;\n"
        "    if (!cyc_tcp_bool(line, \"hold\", &hold) ||\n"
        "        (hold && (!cyc_tcp_long(line, \"frames\", &frames) || frames < 1 || frames > 120))) {\n"
        "        cyc_tcp_err(id, \"visual_hold: hold true|false and frames 1..120 when holding\");\n"
        "        return;\n"
        "    }\n"
        "    s_visual_hold = hold;\n"
        "    s_visual_hold_frames = hold ? (unsigned)frames : 0;\n"
        "    cyc_tcp_ok(id, NULL);\n"
        "}\n\n";
    constexpr std::string_view holdRegistration =
        "\n    cyc_tcp_register(\"visual_hold\", \"freeze last presented frame while emulation continues: hold true|false, frames 1..120\", tcp_visual_hold);";
    constexpr std::string_view frameAnchor = "            cyc_run_frame();\n            cyc_session_frame_end();";
    constexpr std::string_view frameRelease =
        "            cyc_run_frame();\n"
        "            if (s_visual_hold && s_visual_hold_frames && --s_visual_hold_frames == 0) s_visual_hold = false;\n"
        "            cyc_session_frame_end();";
    constexpr std::string_view heldPicture =
        "    if (!gpu_texture) {\n"
        "        if (s_visual_hold && s_visual_hold_pixels && s_visual_hold_w > 0 && s_visual_hold_h > 0) {\n"
        "            w = s_visual_hold_w; h = s_visual_hold_h; pic = s_visual_hold_pixels;\n"
        "        } else {\n"
        "            pic = picture(&w, &h);\n"
        "            if (pic && !s_visual_hold) {\n"
        "                const size_t n = (size_t)w * (size_t)h;\n"
        "                uint32_t *copy = s_visual_hold_pixels;\n"
        "                if (n > s_visual_hold_capacity) {\n"
        "                    copy = (uint32_t *)realloc(s_visual_hold_pixels, n * sizeof(*copy));\n"
        "                    if (copy) s_visual_hold_capacity = n;\n"
        "                }\n"
        "                if (copy) {\n"
        "                    s_visual_hold_pixels = copy; s_visual_hold_w = w; s_visual_hold_h = h;\n"
        "                    memcpy(s_visual_hold_pixels, pic, n * sizeof(*copy));\n"
        "                }\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "#ifdef CYC_WITH_RECOMP_UI";

    const std::size_t functionAt = source.find(functionAnchor);
    const std::size_t registrationAt = source.find(registrationAnchor);
    const std::size_t pictureAt = source.find(pictureAnchor);
    const std::size_t frameAt = source.find(frameAnchor);
    if (functionAt == std::string_view::npos || registrationAt == std::string_view::npos ||
        pictureAt == std::string_view::npos || frameAt == std::string_view::npos ||
        source.find(functionAnchor, functionAt + functionAnchor.size()) != std::string_view::npos ||
        source.find(registrationAnchor, registrationAt + registrationAnchor.size()) != std::string_view::npos ||
        source.find(pictureAnchor, pictureAt + pictureAnchor.size()) != std::string_view::npos ||
        source.find(frameAnchor, frameAt + frameAnchor.size()) != std::string_view::npos)
        return std::nullopt;

    std::string patched(source);
    patched.replace(pictureAt, pictureAnchor.size(), heldPicture.data(), heldPicture.size());
    const std::size_t updatedFrameAt = patched.find(frameAnchor);
    patched.replace(updatedFrameAt, frameAnchor.size(), frameRelease.data(), frameRelease.size());
    patched.insert(functionAt, holdFunction.data(), holdFunction.size());
    const std::size_t updatedRegistrationAt = patched.find(registrationAnchor);
    patched.insert(updatedRegistrationAt + registrationAnchor.size(),
                    holdRegistration.data(), holdRegistration.size());
    return patched;
}
} // namespace rr
