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
        "    /* Retro Roulette defaults to keeping gamepad input active behind the\n"
        "     * run panel, while allowing Settings -> Controls to disable background\n"
        "     * controller input via RR_ALLOW_BACKGROUND_INPUT=0. */\n"
        "    {\n"
        "        const char *bg_env = getenv(\"RR_ALLOW_BACKGROUND_INPUT\");\n"
        "        const char *bg_val = (bg_env && bg_env[0] == '0' && bg_env[1] == '\\0') ? \"0\" : \"1\";\n"
        "        SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, bg_val, SDL_HINT_OVERRIDE);\n"
        "    }";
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

std::optional<std::string> rr::patchRunnerFillWindow(std::string_view rawSource) {
    const std::string sourceText = normalizeLineEndings(rawSource);
    const std::string_view source(sourceText);
    constexpr std::string_view scaleAnchor =
        "static void apply_picture_scale(void)\n"
        "{\n"
        "    int ow = 0, oh = 0;\n"
        "    SDL_GetRendererOutputSize(s_ren, &ow, &oh);\n"
        "    /* Integer scaling cannot fit a picture larger than the drawable. SDL2's\n"
        "     * accelerated renderer can produce a black frame with that negative\n"
        "     * viewport. Fit fractionally until the window is large enough, keeping\n"
        "     * the player's integer-scaling preference for subsequent enlargement. */\n"
        "    SDL_bool integer = s_set.integer_scale && ow >= s_tex_w && oh >= logical_h()\n"
        "                     ? SDL_TRUE : SDL_FALSE;\n"
        "    if (SDL_RenderGetIntegerScale(s_ren) != integer)\n"
        "        SDL_RenderSetIntegerScale(s_ren, integer);\n"
        "}";
    constexpr std::string_view scaleReplacement =
        "static void apply_picture_scale(void)\n"
        "{\n"
        "    if (!s_ren) return;\n"
        "    if (SDL_RenderGetIntegerScale(s_ren) != SDL_FALSE)\n"
        "        SDL_RenderSetIntegerScale(s_ren, SDL_FALSE);\n"
        "    int lw = 0, lh = 0;\n"
        "    SDL_RenderGetLogicalSize(s_ren, &lw, &lh);\n"
        "    if (lw != 0 || lh != 0)\n"
        "        SDL_RenderSetLogicalSize(s_ren, 0, 0);\n"
        "}";
    constexpr std::string_view logicalAnchor =
        "    SDL_RenderSetLogicalSize(s_ren, s_tex_w, logical_h());\n"
        "    apply_picture_scale();";
    constexpr std::string_view logicalReplacement =
        "    apply_picture_scale();";
    constexpr std::string_view zapperAnchor =
        "    SDL_RenderWindowToLogical(s_ren, wx, wy, &lx, &ly);";
    constexpr std::string_view zapperReplacement =
        "    {\n"
        "        int lw = 0, lh = 0;\n"
        "        SDL_RenderGetLogicalSize(s_ren, &lw, &lh);\n"
        "        if (lw > 0 && lh > 0) {\n"
        "            SDL_RenderWindowToLogical(s_ren, wx, wy, &lx, &ly);\n"
        "        } else {\n"
        "            int ww = 0, wh = 0, pw = 0, ph = 0;\n"
        "            SDL_GetWindowSize(s_win, &ww, &wh);\n"
        "            picture(&pw, &ph);\n"
        "            int tlh = logical_h();\n"
        "            lx = (ww > 0 && pw > 0) ? (float)wx * (float)pw / (float)ww : (float)wx;\n"
        "            ly = (wh > 0 && tlh > 0) ? (float)wy * (float)tlh / (float)wh : (float)wy;\n"
        "        }\n"
        "    }";
    constexpr std::string_view dstAnchor =
        "    SDL_Rect dst = { 0, 0, w, h };";
    constexpr std::string_view dstReplacement =
        "    int rr_ow = w, rr_oh = h;\n"
        "    SDL_GetRendererOutputSize(s_ren, &rr_ow, &rr_oh);\n"
        "    if (rr_ow <= 0 || rr_oh <= 0) { rr_ow = w; rr_oh = h; }\n"
        "    int rr_lh = logical_h();\n"
        "    int rr_pic_h = (rr_lh > 0 && rr_lh != h) ? (rr_oh * h / rr_lh) : rr_oh;\n"
        "    SDL_Rect dst = { 0, 0, rr_ow, rr_pic_h };";
    constexpr std::string_view crosshairAnchor =
        "    if (gun.port && s_set.zapper_crosshair && aim_x >= 0 && aim_x < w && !menu_open()) {\n"
        "        int x = aim_x, y = aim_y;";
    constexpr std::string_view crosshairReplacement =
        "    if (gun.port && s_set.zapper_crosshair && aim_x >= 0 && aim_x < w && !menu_open()) {\n"
        "        int x = (w > 0) ? (aim_x * rr_ow / w) : aim_x;\n"
        "        int y = (h > 0) ? (aim_y * rr_pic_h / h) : aim_y;";

    const std::size_t scaleAt = source.find(scaleAnchor);
    const std::size_t logicalFirst = source.find(logicalAnchor);
    const std::size_t logicalSecond = logicalFirst == std::string_view::npos
        ? std::string_view::npos
        : source.find(logicalAnchor, logicalFirst + logicalAnchor.size());
    const std::size_t zapperAt = source.find(zapperAnchor);
    const std::size_t dstAt = source.find(dstAnchor);
    const std::size_t crosshairAt = source.find(crosshairAnchor);

    if (scaleAt == std::string_view::npos ||
        source.find(scaleAnchor, scaleAt + scaleAnchor.size()) != std::string_view::npos ||
        logicalFirst == std::string_view::npos ||
        logicalSecond == std::string_view::npos ||
        source.find(logicalAnchor, logicalSecond + logicalAnchor.size()) != std::string_view::npos ||
        zapperAt == std::string_view::npos ||
        source.find(zapperAnchor, zapperAt + zapperAnchor.size()) != std::string_view::npos ||
        dstAt == std::string_view::npos ||
        source.find(dstAnchor, dstAt + dstAnchor.size()) != std::string_view::npos ||
        crosshairAt == std::string_view::npos ||
        source.find(crosshairAnchor, crosshairAt + crosshairAnchor.size()) != std::string_view::npos ||
        !(scaleAt < logicalFirst && logicalFirst < logicalSecond &&
          logicalSecond < zapperAt && zapperAt < dstAt && dstAt < crosshairAt)) {
        return std::nullopt;
    }

    std::string patched(source);
    patched.replace(crosshairAt, crosshairAnchor.size(), crosshairReplacement);
    patched.replace(dstAt, dstAnchor.size(), dstReplacement);
    patched.replace(zapperAt, zapperAnchor.size(), zapperReplacement);
    patched.replace(logicalSecond, logicalAnchor.size(), logicalReplacement);
    patched.replace(logicalFirst, logicalAnchor.size(), logicalReplacement);
    patched.replace(scaleAt, scaleAnchor.size(), scaleReplacement);
    return patched;
}

std::optional<std::string> rr::patchRunnerAudioController(std::string_view rawSource) {
    const std::string sourceText = normalizeLineEndings(rawSource);
    const std::string_view source(sourceText);

    constexpr std::string_view includeAnchor = "#include <SDL.h>";
    constexpr std::string_view tcpSetupAnchor = "static void tcp_setup(void)\n{";
    constexpr std::string_view tcpAnchor =
        "    cyc_tcp_register(\"quit\", \"close the window (the disk save is written first)\", tcp_quit);";
    constexpr std::string_view pollAnchor =
        "        cyc_tcp_poll();\n"
        "        tcp_tick();";
    constexpr std::string_view audioAnchor =
        "            if (s_set.volume < 100)\n"
        "                for (size_t i = 0; i < n; ++i) pcm[i] = (int16_t)(pcm[i] * s_set.volume / 100);\n"
        "            SDL_QueueAudio(dev, pcm, (Uint32)(n * sizeof(int16_t)));";

    const std::size_t includeAt = source.find(includeAnchor);
    const std::size_t tcpSetupAt = source.find(tcpSetupAnchor);
    const std::size_t tcpAt = source.find(tcpAnchor);
    const std::size_t pollAt = source.find(pollAnchor);
    const std::size_t audioAt = source.find(audioAnchor);

    if (includeAt == std::string_view::npos || tcpSetupAt == std::string_view::npos ||
        tcpAt == std::string_view::npos || pollAt == std::string_view::npos ||
        audioAt == std::string_view::npos ||
        source.find(includeAnchor, includeAt + includeAnchor.size()) != std::string_view::npos ||
        source.find(tcpSetupAnchor, tcpSetupAt + tcpSetupAnchor.size()) != std::string_view::npos ||
        source.find(tcpAnchor, tcpAt + tcpAnchor.size()) != std::string_view::npos ||
        source.find(pollAnchor, pollAt + pollAnchor.size()) != std::string_view::npos ||
        source.find(audioAnchor, audioAt + audioAnchor.size()) != std::string_view::npos ||
        !(includeAt < tcpSetupAt && tcpSetupAt < tcpAt && tcpAt < pollAt && pollAt < audioAt)) {
        return std::nullopt;
    }

    constexpr std::string_view audioBlock =
        "#include <SDL.h>\n"
        "#include <math.h>\n"
        "#include <stdio.h>\n"
        "#include <stdlib.h>\n"
        "#include <string.h>\n\n"
        "typedef struct {\n"
        "    int inited;\n"
        "    int controlled;\n"
        "    int master_pct;\n"
        "    int game_pct;\n"
        "    int normalize;\n"
        "    int muted;\n"
        "    long long last_seq;\n"
        "    unsigned poll_div;\n"
        "    float norm_rms;\n"
        "    float cur_gain;\n"
        "} RrNesAudioCtrl;\n"
        "static RrNesAudioCtrl s_rr_audio = { 0, 0, 70, 100, 1, 0, -1, 0, 0.145f, 1.0f };\n\n"
        "static int rr_audio_clamp(int v, int lo, int hi) {\n"
        "    return v < lo ? lo : (v > hi ? hi : v);\n"
        "}\n"
        "static void rr_audio_init(int fallback_master) {\n"
        "    if (s_rr_audio.inited) return;\n"
        "    s_rr_audio.inited = 1;\n"
        "    s_rr_audio.master_pct = rr_audio_clamp(fallback_master, 0, 100);\n"
        "    s_rr_audio.game_pct = 100;\n"
        "    s_rr_audio.normalize = 0;\n"
        "    s_rr_audio.muted = 0;\n"
        "    s_rr_audio.norm_rms = 0.145f;\n"
        "    s_rr_audio.cur_gain = 1.0f;\n"
        "    const char *m = getenv(\"RR_AUDIO_MASTER\");\n"
        "    const char *g = getenv(\"RR_AUDIO_GAME\");\n"
        "    const char *nz = getenv(\"RR_AUDIO_NORMALIZE\");\n"
        "    const char *mu = getenv(\"RR_AUDIO_MUTE\");\n"
        "    const char *cf = getenv(\"RR_AUDIO_CONTROL_FILE\");\n"
        "    if (m || g || nz || mu || cf) {\n"
        "        s_rr_audio.controlled = 1;\n"
        "        s_rr_audio.normalize = 1;\n"
        "        if (m && m[0]) s_rr_audio.master_pct = rr_audio_clamp(atoi(m), 0, 100);\n"
        "        if (g && g[0]) s_rr_audio.game_pct = rr_audio_clamp(atoi(g), 0, 300);\n"
        "        if (nz && nz[0]) s_rr_audio.normalize = atoi(nz) != 0 ? 1 : 0;\n"
        "        if (mu && mu[0]) s_rr_audio.muted = atoi(mu) != 0 ? 1 : 0;\n"
        "    }\n"
        "}\n"
        "static void rr_audio_poll_file(void) {\n"
        "    rr_audio_init(100);\n"
        "    if ((s_rr_audio.poll_div++ & 3u) != 0u) return;\n"
        "    const char *cf = getenv(\"RR_AUDIO_CONTROL_FILE\");\n"
        "    if (!cf || !cf[0]) return;\n"
        "    FILE *fp = fopen(cf, \"rb\");\n"
        "    if (!fp) return;\n"
        "    char buf[512];\n"
        "    size_t rd = fread(buf, 1, sizeof(buf) - 1, fp);\n"
        "    fclose(fp);\n"
        "    buf[rd] = '\\0';\n"
        "    long long seq = -1;\n"
        "    int master = s_rr_audio.master_pct;\n"
        "    int game = s_rr_audio.game_pct;\n"
        "    int norm = s_rr_audio.normalize;\n"
        "    int muted = s_rr_audio.muted;\n"
        "    char file_gid[128] = \"\";\n"
        "    const char *env_gid = getenv(\"RR_AUDIO_GAME_ID\");\n"
        "    char *p = buf;\n"
        "    while (p && *p) {\n"
        "        char *nl = strchr(p, '\\n');\n"
        "        if (nl) *nl = '\\0';\n"
        "        char *cr = strchr(p, '\\r');\n"
        "        if (cr) *cr = '\\0';\n"
        "        if (strncmp(p, \"seq=\", 4) == 0) seq = strtoll(p + 4, NULL, 10);\n"
        "        else if (strncmp(p, \"master=\", 7) == 0) master = rr_audio_clamp(atoi(p + 7), 0, 100);\n"
        "        else if (strncmp(p, \"game=\", 5) == 0) game = rr_audio_clamp(atoi(p + 5), 0, 300);\n"
        "        else if (strncmp(p, \"normalize=\", 10) == 0) norm = atoi(p + 10) != 0 ? 1 : 0;\n"
        "        else if (strncmp(p, \"muted=\", 6) == 0) muted = atoi(p + 6) != 0 ? 1 : 0;\n"
        "        else if (strncmp(p, \"game_id=\", 8) == 0) snprintf(file_gid, sizeof(file_gid), \"%s\", p + 8);\n"
        "        p = nl ? (nl + 1) : NULL;\n"
        "    }\n"
        "    if (seq >= 0 && seq != s_rr_audio.last_seq) {\n"
        "        s_rr_audio.last_seq = seq;\n"
        "        s_rr_audio.controlled = 1;\n"
        "        s_rr_audio.master_pct = master;\n"
        "        s_rr_audio.normalize = norm;\n"
        "        s_rr_audio.muted = muted;\n"
        "        if (!file_gid[0] || (env_gid && env_gid[0] && strcmp(file_gid, env_gid) == 0))\n"
        "            s_rr_audio.game_pct = game;\n"
        "    }\n"
        "}\n"
        "static float rr_audio_master_gain(int pct) {\n"
        "    if (pct <= 0) return 0.0f;\n"
        "    if (pct >= 100) return 1.0f;\n"
        "    return powf((float)pct / 100.0f, 1.8f);\n"
        "}\n"
        "static float rr_audio_game_gain(int pct) {\n"
        "    if (pct <= 0) return 0.0f;\n"
        "    if (pct <= 100) return powf((float)pct / 100.0f, 1.6f);\n"
        "    if (pct > 300) pct = 300;\n"
        "    return 1.0f + ((float)(pct - 100) / 100.0f);\n"
        "}\n"
        "static void rr_audio_process_s16(int16_t *pcm, size_t frames, int channels, int sample_rate, int fallback_master) {\n"
        "    rr_audio_init(fallback_master);\n"
        "    if (!s_rr_audio.controlled) s_rr_audio.master_pct = rr_audio_clamp(fallback_master, 0, 100);\n"
        "    if (!pcm || frames == 0 || channels <= 0) return;\n"
        "    size_t total = frames * (size_t)channels;\n"
        "    double sum_sq = 0.0;\n"
        "    for (size_t i = 0; i < total; ++i) {\n"
        "        float x = (float)pcm[i] * (1.0f / 32768.0f);\n"
        "        sum_sq += (double)(x * x);\n"
        "    }\n"
        "    float block_rms = sqrtf((float)(sum_sq / (double)total));\n"
        "    float dt = (float)frames / (float)(sample_rate > 0 ? sample_rate : 44100);\n"
        "    if (dt < 0.001f) dt = 0.001f;\n"
        "    if (dt > 0.1f) dt = 0.1f;\n"
        "    if (s_rr_audio.normalize && block_rms >= 0.008f) {\n"
        "        float tau = (block_rms > s_rr_audio.norm_rms) ? 0.18f : 1.50f;\n"
        "        float alpha = 1.0f - expf(-dt / tau);\n"
        "        s_rr_audio.norm_rms += alpha * (block_rms - s_rr_audio.norm_rms);\n"
        "    }\n"
        "    float target_norm = 1.0f;\n"
        "    if (s_rr_audio.normalize) {\n"
        "        float denom = (s_rr_audio.norm_rms > 0.025f) ? s_rr_audio.norm_rms : 0.025f;\n"
        "        target_norm = 0.145f / denom;\n"
        "        if (target_norm < 0.25f) target_norm = 0.25f;\n"
        "        if (target_norm > 5.00f) target_norm = 5.00f;\n"
        "    }\n"
        "    float target_gain = s_rr_audio.muted ? 0.0f : (target_norm * rr_audio_master_gain(s_rr_audio.master_pct) * rr_audio_game_gain(s_rr_audio.game_pct));\n"
        "    float g0 = s_rr_audio.cur_gain;\n"
        "    float slew = 1.0f - expf(-dt / 0.040f);\n"
        "    float g1 = g0 + slew * (target_gain - g0);\n"
        "    float g_step = (g1 - g0) / (float)frames;\n"
        "    for (size_t f = 0; f < frames; ++f) {\n"
        "        float gf = g0 + g_step * (float)f;\n"
        "        for (int c = 0; c < channels; ++c) {\n"
        "            size_t idx = f * (size_t)channels + (size_t)c;\n"
        "            float y = ((float)pcm[idx] * (1.0f / 32768.0f)) * gf;\n"
        "            float ay = fabsf(y);\n"
        "            if (ay > 0.82f) {\n"
        "                float ex = ay - 0.82f;\n"
        "                float lim = 0.82f + 0.175f * (ex / (ex + 0.175f));\n"
        "                y = (y < 0.0f) ? -lim : lim;\n"
        "            }\n"
        "            float sc = y * 32767.0f;\n"
        "            long iv = (long)(sc >= 0.0f ? sc + 0.5f : sc - 0.5f);\n"
        "            if (iv > 32767) iv = 32767;\n"
        "            if (iv < -32768) iv = -32768;\n"
        "            pcm[idx] = (int16_t)iv;\n"
        "        }\n"
        "    }\n"
        "    s_rr_audio.cur_gain = g1;\n"
        "}";

    constexpr std::string_view tcpFn =
        "static void tcp_audio(int id, const char *line)\n"
        "{\n"
        "    long v = 0;\n"
        "    bool b = false;\n"
        "    rr_audio_init(100);\n"
        "    s_rr_audio.controlled = 1;\n"
        "    if (cyc_tcp_long(line, \"master\", &v)) s_rr_audio.master_pct = rr_audio_clamp((int)v, 0, 100);\n"
        "    if (cyc_tcp_long(line, \"game\", &v)) s_rr_audio.game_pct = rr_audio_clamp((int)v, 0, 300);\n"
        "    if (cyc_tcp_bool(line, \"normalize\", &b)) s_rr_audio.normalize = b ? 1 : 0;\n"
        "    else if (cyc_tcp_long(line, \"normalize\", &v)) s_rr_audio.normalize = v != 0 ? 1 : 0;\n"
        "    if (cyc_tcp_bool(line, \"muted\", &b)) s_rr_audio.muted = b ? 1 : 0;\n"
        "    else if (cyc_tcp_long(line, \"muted\", &v)) s_rr_audio.muted = v != 0 ? 1 : 0;\n"
        "    char fields[192];\n"
        "    snprintf(fields, sizeof(fields), \"\\\"master\\\":%d,\\\"game\\\":%d,\\\"normalize\\\":%s,\\\"muted\\\":%s\",\n"
        "             s_rr_audio.master_pct, s_rr_audio.game_pct,\n"
        "             s_rr_audio.normalize ? \"true\" : \"false\", s_rr_audio.muted ? \"true\" : \"false\");\n"
        "    cyc_tcp_ok(id, fields);\n"
        "}\n\n"
        "static void tcp_setup(void)\n{";

    constexpr std::string_view tcpRegReplacement =
        "    cyc_tcp_register(\"quit\", \"close the window (the disk save is written first)\", tcp_quit);\n"
        "    cyc_tcp_register(\"audio\", \"live master/game volume, normalize, muted\", tcp_audio);";

    constexpr std::string_view pollReplacement =
        "        cyc_tcp_poll();\n"
        "        tcp_tick();\n"
        "        rr_audio_poll_file();";

    constexpr std::string_view audioReplacement =
        "            rr_audio_process_s16(pcm, n, 1, s_audio_rate > 0 ? s_audio_rate : have.freq, s_set.volume);\n"
        "            SDL_QueueAudio(dev, pcm, (Uint32)(n * sizeof(int16_t)));";

    std::string patched(source);
    patched.replace(audioAt, audioAnchor.size(), audioReplacement);
    patched.replace(pollAt, pollAnchor.size(), pollReplacement);
    patched.replace(tcpAt, tcpAnchor.size(), tcpRegReplacement);
    patched.replace(tcpSetupAt, tcpSetupAnchor.size(), tcpFn);
    patched.replace(includeAt, includeAnchor.size(), audioBlock);
    return patched;
}
