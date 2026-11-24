#include "runner_audio_patch.hpp"

namespace rr {
namespace {
std::string normalizeLineEndings(std::string_view source) {
    std::string out;
    out.reserve(source.size());
    for (std::size_t i = 0; i < source.size(); ++i) {
        if (source[i] == '\r' && i + 1 < source.size() && source[i + 1] == '\n') continue;
        out.push_back(source[i]);
    }
    return out;
}
} // namespace

std::optional<std::string> patchFastForwardAudio(std::string_view rawSource) {
    const std::string sourceText = normalizeLineEndings(rawSource);
    const std::string_view source(sourceText);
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

std::optional<std::string> patchRunnerVisualHold(std::string_view rawSource) {
    const std::string sourceText = normalizeLineEndings(rawSource);
    const std::string_view source(sourceText);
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

std::optional<std::string> rr::patchRunnerFullPause(std::string_view rawSource) {
    const std::string sourceText = normalizeLineEndings(rawSource);
    const std::string_view source(sourceText);
    constexpr std::string_view handlerAnchor = "static void tcp_window_size(int id, const char *line)\n{";
    constexpr std::string_view registrationAnchor =
        "    cyc_tcp_register(\"window_size\", \"resize the window (Fit follows its drawable): w, h\", tcp_window_size);";
    constexpr std::string_view frameAnchor = "if (online || (!open && !inactive)) {";
    constexpr std::string_view audioAnchor =
        "if (replay || !dev || open || inactive || !s_set.audio_enabled || SDL_GetQueuedAudioSize(dev) >= (Uint32)(have.freq / 10) * 2)";
    const auto handlerPos = source.find(handlerAnchor);
    const auto registrationPos = source.find(registrationAnchor);
    const auto framePos = source.find(frameAnchor);
    const auto audioPos = source.find(audioAnchor);
    if (handlerPos == std::string_view::npos || registrationPos == std::string_view::npos ||
        framePos == std::string_view::npos || audioPos == std::string_view::npos ||
        source.find(handlerAnchor, handlerPos + handlerAnchor.size()) != std::string_view::npos ||
        source.find(registrationAnchor, registrationPos + registrationAnchor.size()) != std::string_view::npos ||
        source.find(frameAnchor, framePos + frameAnchor.size()) != std::string_view::npos ||
        source.find(audioAnchor, audioPos + audioAnchor.size()) != std::string_view::npos) return std::nullopt;
    std::string patched(source);
    const std::string handler =
        "static bool s_rr_full_paused;\n\n"
        "static void tcp_full_pause(int id, const char *line)\n"
        "{\n"
        "    bool paused = false;\n"
        "    if (!cyc_tcp_bool(line, \"paused\", &paused)) { cyc_tcp_err(id, \"full_pause: paused true|false\"); return; }\n"
        "    s_rr_full_paused = paused;\n"
        "    if (s_audio_dev) { SDL_ClearQueuedAudio(s_audio_dev); SDL_PauseAudioDevice(s_audio_dev, paused ? 1 : 0); }\n"
        "    cyc_tcp_ok(id, NULL);\n"
        "}\n\n";
    patched.insert(handlerPos, handler);
    const auto reg = patched.find(registrationAnchor);
    patched.insert(reg + registrationAnchor.size(),
        "\n    cyc_tcp_register(\"full_pause\", \"fully pause guest execution and audio: paused true|false\", tcp_full_pause);");
    const auto frame = patched.find(frameAnchor);
    patched.replace(frame, frameAnchor.size(), "if (!s_rr_full_paused && (online || (!open && !inactive))) {");
    const auto audio = patched.find(audioAnchor);
    patched.replace(audio, audioAnchor.size(),
        "if (replay || !dev || s_rr_full_paused || open || inactive || !s_set.audio_enabled || SDL_GetQueuedAudioSize(dev) >= (Uint32)(have.freq / 10) * 2)");
    return patched;
}

std::optional<std::string> rr::patchRunnerBackgroundControllerInput(std::string_view rawSource) {
    const std::string sourceText = normalizeLineEndings(rawSource);
    const std::string_view source(sourceText);
    constexpr std::string_view original =
        "    /* A hidden window never has the keyboard focus, and SDL drops controller\n"
        "     * input for an unfocused application unless told otherwise. */\n"
        "    if (s_hidden) SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, \"1\");";
    constexpr std::string_view replacement =
        "    /* The launcher run panel can stay above this window. Force SDL to keep\n"
        "     * gamepad events available even while the native game is unfocused. */\n"
        "    SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, \"1\", SDL_HINT_OVERRIDE);";
    const std::size_t at = source.find(original);
    if (at == std::string_view::npos || source.find(original, at + original.size()) != std::string_view::npos)
        return std::nullopt;
    std::string patched(source);
    patched.replace(at, original.size(), replacement);
    return patched;
}

std::optional<std::string> rr::patchWindowInputControllerPassthrough(std::string_view rawSource) {
    const std::string sourceText = normalizeLineEndings(rawSource);
    const std::string_view source(sourceText);
    constexpr std::string_view original =
        "    memcpy(buttons, input_held, count < 4 ? count : 4);\n"
        "    if (disk_event_count) disk_tick(frame);\n"
        "    return true;";
    constexpr std::string_view replacement =
        "    /* Blend startup buttons with live SDL input instead of masking the player's pad. */\n"
        "    if (input_count > 0 && input_next < input_count) {\n"
        "        for (size_t i = 0; i < count && i < 4; ++i) {\n"
        "            buttons[i] |= input_held[i];\n"
        "            if ((buttons[i] & 0x0C) == 0x0C) buttons[i] &= (uint8_t)~0x0C;\n"
        "            if ((buttons[i] & 0x03) == 0x03) buttons[i] &= (uint8_t)~0x03;\n"
        "        }\n"
        "    }\n"
        "    if (disk_event_count) disk_tick(frame);\n"
        "    return input_count > 0 && input_next < input_count;";
    const std::size_t at = source.find(original);
    if (at == std::string_view::npos || source.find(original, at + original.size()) != std::string_view::npos)
        return std::nullopt;
    std::string patched(source);
    patched.replace(at, original.size(), replacement);
    return patched;
}

std::optional<std::string> rr::patchRunnerExitRamDump(std::string_view rawSource) {
    const std::string sourceText = normalizeLineEndings(rawSource);
    const std::string_view source(sourceText);
    constexpr std::string_view anchor =
        "    cyc_diagnostics_note(\"game loop ended; releasing SDL resources\");\n"
        "    save_settings();\n"
        "    cyc_tcp_stop();";
    constexpr std::string_view replacement =
        "    {\n"
        "        const char *dump_dir = getenv(\"RR_MEM_DUMP_DIR\");\n"
        "        if (dump_dir && dump_dir[0]) {\n"
        "            char dump_path[4096];\n"
        "            snprintf(dump_path, sizeof(dump_path), \"%s/last-game-ram.txt\", dump_dir);\n"
        "            FILE *df = fopen(dump_path, \"w\");\n"
        "            if (df) {\n"
        "                fprintf(df, \"console: NES\\nframes: %ld\\n\", s_frames_done);\n"
        "                fprintf(df, \"\\n-- internal RAM $0000-$07FF\\n\");\n"
        "                for (unsigned base = 0x0000u; base < 0x0800u; base += 32u) {\n"
        "                    fprintf(df, \"$%04X:\", base);\n"
        "                    for (unsigned i = 0; i < 32u; ++i) {\n"
        "                        uint8_t v = 0;\n"
        "                        cyc_debug_peek((uint16_t)(base + i), &v);\n"
        "                        fprintf(df, \" %02X\", v);\n"
        "                    }\n"
        "                    fprintf(df, \"\\n\");\n"
        "                }\n"
        "                fprintf(df, \"\\n-- cart/WRAM $6000-$7FFF\\n\");\n"
        "                for (unsigned base = 0x6000u; base < 0x8000u; base += 32u) {\n"
        "                    fprintf(df, \"$%04X:\", base);\n"
        "                    for (unsigned i = 0; i < 32u; ++i) {\n"
        "                        uint8_t v = 0;\n"
        "                        cyc_debug_peek((uint16_t)(base + i), &v);\n"
        "                        fprintf(df, \" %02X\", v);\n"
        "                    }\n"
        "                    fprintf(df, \"\\n\");\n"
        "                }\n"
        "                fclose(df);\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "    cyc_diagnostics_note(\"game loop ended; releasing SDL resources\");\n"
        "    save_settings();\n"
        "    cyc_tcp_stop();";
    const std::size_t at = source.find(anchor);
    if (at == std::string_view::npos || source.find(anchor, at + anchor.size()) != std::string_view::npos)
        return std::nullopt;
    std::string patched(source);
    patched.replace(at, anchor.size(), replacement);
    return patched;
}
