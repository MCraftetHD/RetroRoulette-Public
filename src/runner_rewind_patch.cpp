#include "runner_rewind_patch.hpp"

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

std::optional<std::string> insertAtUnique(std::string_view rawSource, std::string_view anchor,
                                          std::string_view insertion, bool before) {
    std::string patched = normalizeLineEndings(rawSource);
    const auto at = patched.find(anchor);
    if (at == std::string::npos || patched.find(anchor, at + anchor.size()) != std::string::npos)
        return std::nullopt;
    patched.insert(before ? at : at + anchor.size(), insertion.data(), insertion.size());
    return patched;
}

std::optional<std::string> replaceUnique(std::string_view rawSource, std::string_view anchor,
                                         std::string_view replacement) {
    std::string patched = normalizeLineEndings(rawSource);
    const auto at = patched.find(anchor);
    if (at == std::string::npos || patched.find(anchor, at + anchor.size()) != std::string::npos)
        return std::nullopt;
    patched.replace(at, anchor.size(), replacement.data(), replacement.size());
    return patched;
}
}

std::optional<std::string> patchRunnerRewindStateUiHeader(std::string_view source) {
    constexpr std::string_view anchor = "bool cyc_state_ui_open(int rewind);";
    constexpr std::string_view declaration =
        "\nbool cyc_state_ui_rewind_seconds(int seconds);"
        "\nvoid cyc_state_ui_set_rewind_enabled(int on);";
    return insertAtUnique(source, anchor, declaration, false);
}

std::optional<std::string> patchRunnerRewindStateUi(std::string_view source) {
    constexpr std::string_view anchor = "extern \"C\" bool cyc_state_ui_open(int rewind) {";
    constexpr std::string_view implementation =
        "static int s_rr_ui_rw_override = -1;\n"
        "static bool rr_ui_rewind_unlocked(void) {\n"
        "    if (s_rr_ui_rw_override >= 0) return s_rr_ui_rw_override != 0;\n"
        "    const char *rr_rw_u = std::getenv(\"RR_REWIND_UNLOCKED\");\n"
        "    return rr_rw_u && rr_rw_u[0] == '1';\n"
        "}\n"
        "extern \"C\" void cyc_state_ui_set_rewind_enabled(int on) {\n"
        "    s_rr_ui_rw_override = on ? 1 : 0;\n"
        "    enabled = (on != 0);\n"
        "}\n"
        "extern \"C\" bool cyc_state_ui_rewind_seconds(int seconds) {\n"
        "    if (!rr_ui_rewind_unlocked()) {\n"
        "        announce(\"Rewind is locked (unlock in 1337 menu)\");\n"
        "        return false;\n"
        "    }\n"
        "    if (seconds < 1 || seconds > 60 || !enabled || !available() || history.empty() ||\n"
        "        !host.frames_done || host.frame_seconds <= 0.0) return false;\n"
        "    const long now = host.frames_done();\n"
        "    long frames_back = static_cast<long>(seconds / host.frame_seconds);\n"
        "    if (frames_back < 1) frames_back = 1;\n"
        "    const long target = now - frames_back;\n"
        "    size_t chosen = 0;\n"
        "    for (size_t i = 0; i < history.size(); ++i) {\n"
        "        if (history[i].frame > target) break;\n"
        "        chosen = i;\n"
        "    }\n"
        "    const uint32_t tick = history[chosen].tick;\n"
        "    size_t n = 0;\n"
        "    const uint8_t *blob = rbe_snap_ring_peek(ring, tick, &n);\n"
        "    char error[256]{};\n"
        "    if (!blob || !host.state_restore(blob, n, error, sizeof(error))) {\n"
        "        announce(blob ? error : \"History entry unavailable\");\n"
        "        return false;\n"
        "    }\n"
        "    rbe_snap_ring_drop_after(ring, tick);\n"
        "    while (!history.empty() && history.back().tick > tick) {\n"
        "        release(history.back().thumb);\n"
        "        history.pop_back();\n"
        "    }\n"
        "    last_capture = history[chosen].frame;\n"
        "    mode = 0;\n"
        "    announce(\"Rewound by Twitch redemption\");\n"
        "    return true;\n"
        "}\n\n";
    auto withTwitch = insertAtUnique(source, anchor, implementation, true);
    if (!withTwitch) return std::nullopt;
    constexpr std::string_view openAnchor = "extern \"C\" bool cyc_state_ui_open(int rewind) {";
    constexpr std::string_view openGate =
        "extern \"C\" bool cyc_state_ui_open(int rewind) {\n"
        "    if (rewind) {\n"
        "        if (!rr_ui_rewind_unlocked()) { announce(\"Rewind is locked (unlock in 1337 menu)\"); return false; }\n"
        "    }\n"
        "    if (rewind && !enabled) { announce(\"Rewind is locked (enable in 1337 menu)\"); return false; }\n"
        "    if (!rewind) {\n"
        "        const char *rr_u = std::getenv(\"RR_SAVESTATES_UNLOCKED\");\n"
        "        if (!rr_u || rr_u[0] != '1') { announce(\"Save states are locked (unlock in 1337 menu)\"); return false; }\n"
        "    }";
    return replaceUnique(*withTwitch, openAnchor, openGate);
}

std::optional<std::string> patchRunnerTetrisOverlayUiHeader(std::string_view source) {
    constexpr std::string_view anchor = "bool cyc_state_ui_is_open(void);";
    constexpr std::string_view declaration =
        "\nvoid cyc_state_ui_tetris_overlay(int active, int seconds, int lines, int goal);"
        "\nbool cyc_state_ui_tetris_overlay_active(void);";
    return insertAtUnique(source, anchor, declaration, false);
}

std::optional<std::string> patchRunnerTetrisOverlayUi(std::string_view source) {
    constexpr std::string_view stateAnchor = "long last_capture = -1;";
    constexpr std::string_view state =
        "\nbool tetris_overlay_active;\n"
        "int tetris_overlay_seconds;\n"
        "int tetris_overlay_lines;\n"
        "int tetris_overlay_goal = 10;\n";
    auto withState = insertAtUnique(source, stateAnchor, state, false);
    if (!withState) return std::nullopt;
    constexpr std::string_view apiAnchor =
        "extern \"C\" bool cyc_state_ui_is_open(void) { return mode != 0; }";
    constexpr std::string_view api =
        "extern \"C\" void cyc_state_ui_tetris_overlay(int active, int seconds, int lines, int goal) {\n"
        "    tetris_overlay_active = active != 0;\n"
        "    tetris_overlay_seconds = std::clamp(seconds, 0, 359999);\n"
        "    tetris_overlay_lines = std::clamp(lines, 0, 9999);\n"
        "    tetris_overlay_goal = std::clamp(goal, 1, 9999);\n"
        "}\n"
        "extern \"C\" bool cyc_state_ui_tetris_overlay_active(void) { return tetris_overlay_active; }\n";
    auto withApi = insertAtUnique(*withState, apiAnchor, api, false);
    if (!withApi) return std::nullopt;
    constexpr std::string_view renderAnchor =
        "extern \"C\" void cyc_state_ui_render(void) {\n    if (!mode) return;";
    constexpr std::string_view render =
        "extern \"C\" void cyc_state_ui_render(void) {\n"
        "    if (!mode) {\n"
        "        if (tetris_overlay_active) {\n"
        "            if (font) ImGui::PushFont(font);\n"
        "            ImGuiViewport *vp = ImGui::GetMainViewport();\n"
        "            ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + 22.f, vp->WorkPos.y + 22.f), ImGuiCond_Always);\n"
        "            ImGui::SetNextWindowBgAlpha(.86f);\n"
        "            ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(.035f,.055f,.085f,.90f));\n"
        "            ImGui::Begin(\"RETRO ROULETTE · TETRIS CHALLENGE\", nullptr,\n"
        "                ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |\n"
        "                ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |\n"
        "                ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs);\n"
        "            const int minutes = tetris_overlay_seconds / 60;\n"
        "            const int seconds = tetris_overlay_seconds % 60;\n"
        "            ImGui::TextColored(ImVec4(.77f,.95f,.42f,1.f), \"TIME  %02d:%02d\", minutes, seconds);\n"
        "            const float fraction = std::clamp(static_cast<float>(tetris_overlay_lines) / tetris_overlay_goal, 0.f, 1.f);\n"
        "            ImGui::ProgressBar(fraction, ImVec2(240.f, 16.f), \"\");\n"
        "            ImGui::Text(\"LINES  %d / %d\", tetris_overlay_lines, tetris_overlay_goal);\n"
        "            ImGui::End();\n"
        "            ImGui::PopStyleColor();\n"
        "            if (font) ImGui::PopFont();\n"
        "        }\n"
        "        return;\n"
        "    }";
    return replaceUnique(*withApi, renderAnchor, render);
}

std::optional<std::string> patchRunnerTetrisOverlayImgui(std::string_view source) {
    constexpr std::string_view anchor =
        "if (!recomp_runtime_ui_is_open(ui) && !recomp_runtime_ui_toast_visible(ui) && !cyc_state_ui_is_open()) {";
    constexpr std::string_view replacement =
        "if (!recomp_runtime_ui_is_open(ui) && !recomp_runtime_ui_toast_visible(ui) &&\n"
        "        !cyc_state_ui_is_open() && !cyc_state_ui_tetris_overlay_active()) {";
    return replaceUnique(source, anchor, replacement);
}

std::optional<std::string> patchRunnerTetrisOverlayTcp(std::string_view source) {
    constexpr std::string_view setupAnchor = "static void tcp_setup(void)\n{";
    constexpr std::string_view handler =
        "#ifdef CYC_WITH_RECOMP_UI\n"
        "static void tcp_tetris_overlay(int id, const char *line)\n"
        "{\n"
        "    bool active = false; long seconds = 0, lines = 0, goal = 0;\n"
        "    if (!cyc_tcp_bool(line, \"active\", &active) ||\n"
        "        !cyc_tcp_long(line, \"seconds\", &seconds) || seconds < 0 || seconds > 359999 ||\n"
        "        !cyc_tcp_long(line, \"lines\", &lines) || lines < 0 || lines > 9999 ||\n"
        "        !cyc_tcp_long(line, \"goal\", &goal) || goal < 1 || goal > 9999) {\n"
        "        cyc_tcp_err(id, \"tetris_overlay: active, seconds, lines, goal\");\n"
        "        return;\n"
        "    }\n"
        "    cyc_state_ui_tetris_overlay(active ? 1 : 0, (int)seconds, (int)lines, (int)goal);\n"
        "    cyc_tcp_ok(id, NULL);\n"
        "}\n"
        "#endif\n\n";
    auto withHandler = insertAtUnique(source, setupAnchor, handler, true);
    if (!withHandler) return std::nullopt;
    constexpr std::string_view stateRegistration =
        "cyc_tcp_register(\"state\", \"frame, menu, drive, toast, HLE, disk save, bindings, build\", tcp_state);";
    constexpr std::string_view registration =
        "\n#ifdef CYC_WITH_RECOMP_UI\n"
        "    cyc_tcp_register(\"tetris_overlay\", \"native Tetris timer and line goal overlay\", tcp_tetris_overlay);\n"
        "#endif";
    return insertAtUnique(*withHandler, stateRegistration, registration, false);
}

std::optional<std::string> patchRunnerRewindTcp(std::string_view source) {
    constexpr std::string_view setupAnchor = "static void tcp_setup(void)\n{";
    constexpr std::string_view stateRegistration =
        "    cyc_tcp_register(\"state\", \"frame, menu, drive, toast, HLE, disk save, bindings, build\", tcp_state);";
    constexpr std::string_view handler =
        "static int s_rr_rw_unlocked_override = -1;\n"
        "static long long s_rr_rw_ctrl_seq = -1;\n"
        "static long long s_rr_rw_ctrl_trigger = 0;\n"
        "static unsigned s_rr_rw_ctrl_div = 0;\n"
        "static int s_rr_rw_pending_trigger = -1;\n\n"
        "static bool rr_rewind_unlocked(void)\n"
        "{\n"
        "    if (s_rr_rw_unlocked_override >= 0) return s_rr_rw_unlocked_override != 0;\n"
        "    const char *v = getenv(\"RR_REWIND_UNLOCKED\");\n"
        "    return v && v[0] == '1';\n"
        "}\n\n"
        "static bool s_rr_rw_active;\n"
        "#ifndef CYC_WITH_RECOMP_UI\n"
        "typedef struct {\n"
        "    uint8_t *blob;\n"
        "    size_t len;\n"
        "    long frame;\n"
        "} RrRewindSlot;\n"
        "enum { RR_RW_MAX_SLOTS = 240 };\n"
        "static RrRewindSlot s_rr_rw_slots[RR_RW_MAX_SLOTS];\n"
        "static int s_rr_rw_count;\n"
        "static long s_rr_rw_last_frame = -1;\n"
        "static int s_rr_rw_cooldown;\n\n"
        "static void rr_rw_clear(void)\n"
        "{\n"
        "    for (int i = 0; i < s_rr_rw_count; ++i) {\n"
        "        free(s_rr_rw_slots[i].blob);\n"
        "        s_rr_rw_slots[i].blob = NULL;\n"
        "        s_rr_rw_slots[i].len = 0;\n"
        "        s_rr_rw_slots[i].frame = 0;\n"
        "    }\n"
        "    s_rr_rw_count = 0;\n"
        "    s_rr_rw_last_frame = -1;\n"
        "}\n\n"
        "static void rr_rw_maybe_capture(long frame)\n"
        "{\n"
        "    int depth = s_set.rewind_depth;\n"
        "    int interval = s_set.rewind_interval;\n"
        "    if (!rr_rewind_unlocked() || !s_set.rewind_enabled || !states_available()) {\n"
        "        if (s_rr_rw_count > 0) rr_rw_clear();\n"
        "        return;\n"
        "    }\n"
        "    if (depth < 4) depth = 4;\n"
        "    if (depth > RR_RW_MAX_SLOTS) depth = RR_RW_MAX_SLOTS;\n"
        "    if (interval < 1) interval = 1;\n"
        "    if (interval > 60) interval = 60;\n"
        "    if (frame < s_rr_rw_last_frame) rr_rw_clear();\n"
        "    if (s_rr_rw_last_frame >= 0 && frame - s_rr_rw_last_frame < interval) return;\n"
        "    uint8_t *blob = NULL;\n"
        "    size_t len = 0;\n"
        "    char err[256] = {0};\n"
        "    if (!cyc_state_save(&blob, &len, err, sizeof(err)) || !blob || !len) {\n"
        "        free(blob);\n"
        "        return;\n"
        "    }\n"
        "    if (s_rr_rw_count >= depth) {\n"
        "        int drop = s_rr_rw_count - depth + 1;\n"
        "        for (int i = 0; i < drop; ++i) free(s_rr_rw_slots[i].blob);\n"
        "        memmove(s_rr_rw_slots, s_rr_rw_slots + drop,\n"
        "                (size_t)(s_rr_rw_count - drop) * sizeof(s_rr_rw_slots[0]));\n"
        "        s_rr_rw_count -= drop;\n"
        "    }\n"
        "    s_rr_rw_slots[s_rr_rw_count].blob = blob;\n"
        "    s_rr_rw_slots[s_rr_rw_count].len = len;\n"
        "    s_rr_rw_slots[s_rr_rw_count].frame = frame;\n"
        "    ++s_rr_rw_count;\n"
        "    s_rr_rw_last_frame = frame;\n"
        "}\n\n"
        "static bool rr_rw_restore_index(int index)\n"
        "{\n"
        "    if (index < 0 || index >= s_rr_rw_count || !states_available()) return false;\n"
        "    char err[256] = {0};\n"
        "    if (!restore_state_blob(s_rr_rw_slots[index].blob, s_rr_rw_slots[index].len, err, sizeof(err)))\n"
        "        return false;\n"
        "    for (int i = index + 1; i < s_rr_rw_count; ++i) {\n"
        "        free(s_rr_rw_slots[i].blob);\n"
        "        s_rr_rw_slots[i].blob = NULL;\n"
        "        s_rr_rw_slots[i].len = 0;\n"
        "        s_rr_rw_slots[i].frame = 0;\n"
        "    }\n"
        "    s_rr_rw_count = index + 1;\n"
        "    s_rr_rw_last_frame = s_rr_rw_slots[index].frame;\n"
        "    return true;\n"
        "}\n\n"
        "static bool rr_rw_step_back(void)\n"
        "{\n"
        "    if (s_rr_rw_count <= 0) return false;\n"
        "    int idx = s_rr_rw_count - 1;\n"
        "    if (idx > 0 && s_frames_done - s_rr_rw_slots[idx].frame < 8) --idx;\n"
        "    if (!rr_rw_restore_index(idx)) return false;\n"
        "    if (idx > 0) {\n"
        "        free(s_rr_rw_slots[idx].blob);\n"
        "        s_rr_rw_slots[idx].blob = NULL;\n"
        "        s_rr_rw_slots[idx].len = 0;\n"
        "        s_rr_rw_slots[idx].frame = 0;\n"
        "        s_rr_rw_count = idx;\n"
        "        s_rr_rw_last_frame = s_rr_rw_slots[idx - 1].frame;\n"
        "    }\n"
        "    return true;\n"
        "}\n\n"
        "static bool rr_rw_rewind_seconds(int seconds)\n"
        "{\n"
        "    if (seconds < 1 || seconds > 60 || !rr_rewind_unlocked() || !s_set.rewind_enabled || s_rr_rw_count <= 0) return false;\n"
        "    long frames_back = (long)seconds * 60L;\n"
        "    if (frames_back < 1) frames_back = 1;\n"
        "    const long target = s_frames_done - frames_back;\n"
        "    int chosen = 0;\n"
        "    for (int i = 0; i < s_rr_rw_count; ++i) {\n"
        "        if (s_rr_rw_slots[i].frame > target) break;\n"
        "        chosen = i;\n"
        "    }\n"
        "    return rr_rw_restore_index(chosen);\n"
        "}\n"
        "#endif\n\n"
        "static void rr_rw_apply_live_config(bool enabled, int depth, int interval)\n"
        "{\n"
        "    s_rr_rw_unlocked_override = enabled ? 1 : 0;\n"
        "    s_set.rewind_enabled = enabled ? 1 : 0;\n"
        "    if (depth >= 4 && depth <= 240) s_set.rewind_depth = depth;\n"
        "    if (interval >= 1 && interval <= 60) s_set.rewind_interval = interval;\n"
        "#ifdef CYC_WITH_RECOMP_UI\n"
        "    cyc_state_ui_set_rewind_enabled(enabled ? 1 : 0);\n"
        "#else\n"
        "    if (!enabled && s_rr_rw_count > 0) rr_rw_clear();\n"
        "#endif\n"
        "}\n\n"
        "static void rr_rw_poll_control_file(void)\n"
        "{\n"
        "    if ((s_rr_rw_ctrl_div++ & 7u) != 0u) return;\n"
        "    const char *cf = getenv(\"RR_REWIND_CONTROL_FILE\");\n"
        "    if (!cf || !cf[0]) return;\n"
        "    FILE *fp = fopen(cf, \"rb\");\n"
        "    if (!fp) return;\n"
        "    char buf[512];\n"
        "    size_t rd = fread(buf, 1, sizeof(buf) - 1, fp);\n"
        "    fclose(fp);\n"
        "    buf[rd] = '\\0';\n"
        "    long long seq = -1;\n"
        "    int enabled = rr_rewind_unlocked() ? 1 : 0;\n"
        "    int depth = s_set.rewind_depth;\n"
        "    int interval = s_set.rewind_interval;\n"
        "    long long trigger = -1;\n"
        "    int trigger_seconds = 0;\n"
        "    char *p = buf;\n"
        "    while (p && *p) {\n"
        "        char *nl = strchr(p, '\\n');\n"
        "        if (nl) *nl = '\\0';\n"
        "        char *cr = strchr(p, '\\r');\n"
        "        if (cr) *cr = '\\0';\n"
        "        if (strncmp(p, \"seq=\", 4) == 0) seq = strtoll(p + 4, NULL, 10);\n"
        "        else if (strncmp(p, \"enabled=\", 8) == 0) enabled = atoi(p + 8) ? 1 : 0;\n"
        "        else if (strncmp(p, \"depth=\", 6) == 0) depth = atoi(p + 6);\n"
        "        else if (strncmp(p, \"interval=\", 9) == 0) interval = atoi(p + 9);\n"
        "        else if (strncmp(p, \"trigger=\", 8) == 0) trigger = strtoll(p + 8, NULL, 10);\n"
        "        else if (strncmp(p, \"trigger_seconds=\", 16) == 0) trigger_seconds = atoi(p + 16);\n"
        "        p = nl ? (nl + 1) : NULL;\n"
        "    }\n"
        "    if (seq < 0 || seq == s_rr_rw_ctrl_seq) return;\n"
        "    s_rr_rw_ctrl_seq = seq;\n"
        "    rr_rw_apply_live_config(enabled != 0, depth, interval);\n"
        "    if (trigger > s_rr_rw_ctrl_trigger) {\n"
        "        s_rr_rw_ctrl_trigger = trigger;\n"
        "        if (rr_rewind_unlocked() && s_set.rewind_enabled) {\n"
        "            s_rr_rw_pending_trigger = trigger_seconds;\n"
        "        }\n"
        "    }\n"
        "}\n\n"
        "static void tcp_rewind_config(int id, const char *line)\n"
        "{\n"
        "    bool enabled = rr_rewind_unlocked();\n"
        "    long depth = s_set.rewind_depth;\n"
        "    long interval = s_set.rewind_interval;\n"
        "    (void)cyc_tcp_bool(line, \"enabled\", &enabled);\n"
        "    (void)cyc_tcp_long(line, \"depth\", &depth);\n"
        "    (void)cyc_tcp_long(line, \"interval\", &interval);\n"
        "    rr_rw_apply_live_config(enabled, (int)depth, (int)interval);\n"
        "    cyc_tcp_ok(id, NULL);\n"
        "}\n\n"
        "static void tcp_rewind(int id, const char *line)\n"
        "{\n"
        "    long seconds = 5;\n"
        "    if (cyc_tcp_long(line, \"seconds\", &seconds)) {\n"
        "        if (seconds < 1 || seconds > 60) {\n"
        "            cyc_tcp_err(id, \"rewind: seconds must be 1..60\");\n"
        "            return;\n"
        "        }\n"
        "    }\n"
        "#ifdef CYC_WITH_RECOMP_UI\n"
        "    if (!cyc_state_ui_rewind_seconds((int)seconds)) {\n"
        "#else\n"
        "    if (!rr_rw_rewind_seconds((int)seconds)) {\n"
        "#endif\n"
        "        cyc_tcp_err(id, \"rewind history is unavailable or too short\");\n"
        "        return;\n"
        "    }\n"
        "    cyc_tcp_ok(id, NULL);\n"
        "}\n\n";
    constexpr std::string_view registration =
        "\n    cyc_tcp_register(\"rewind\", \"restore a point this many seconds ago: seconds 1..60\", tcp_rewind);"
        "\n    cyc_tcp_register(\"rewind_config\", \"enable or configure live rewind: enabled, depth, interval\", tcp_rewind_config);";

    auto withHandler = insertAtUnique(source, setupAnchor, handler, true);
    if (!withHandler) return std::nullopt;
    return insertAtUnique(*withHandler, stateRegistration, registration, false);
}

std::optional<std::string> patchRunnerNativeRewindLoop(std::string_view source) {
    constexpr std::string_view pausedLoopAnchor =
        "        if (!s_rr_full_paused && (online || (!open && !inactive))) {";
    constexpr std::string_view rawLoopAnchor =
        "        if (online || (!open && !inactive)) {";
    constexpr std::string_view pausedLoopReplacement =
        "        rr_rw_poll_control_file();\n"
        "#ifdef CYC_WITH_RECOMP_UI\n"
        "        if (!online && !open && !inactive && !s_rr_full_paused && s_rr_rw_pending_trigger >= 0) {\n"
        "            int trig_secs = s_rr_rw_pending_trigger;\n"
        "            s_rr_rw_pending_trigger = -1;\n"
        "            if (trig_secs > 0) (void)cyc_state_ui_rewind_seconds(trig_secs);\n"
        "            else (void)cyc_state_ui_open(1);\n"
        "        }\n"
        "#else\n"
        "        if (!online && !open && !inactive && !s_rr_full_paused && s_rr_rw_pending_trigger >= 0) {\n"
        "            int trig_secs = s_rr_rw_pending_trigger;\n"
        "            s_rr_rw_pending_trigger = -1;\n"
        "            if (trig_secs > 0) (void)rr_rw_rewind_seconds(trig_secs);\n"
        "            else (void)rr_rw_step_back();\n"
        "        }\n"
        "        s_rr_rw_active = !online && !open && !inactive && !s_rr_full_paused &&\n"
        "                         rr_rewind_unlocked() && s_set.rewind_enabled && st.shortcut[CYC_SC_REWIND];\n"
        "        if (s_rr_rw_active) {\n"
        "            if (edge[CYC_SC_REWIND] || s_rr_rw_cooldown <= 0) {\n"
        "                rr_rw_step_back();\n"
        "                s_rr_rw_cooldown = 5;\n"
        "            } else {\n"
        "                --s_rr_rw_cooldown;\n"
        "            }\n"
        "        } else {\n"
        "            s_rr_rw_cooldown = 0;\n"
        "        }\n"
        "#endif\n"
        "        if (!s_rr_full_paused && !s_rr_rw_active && (online || (!open && !inactive))) {";
    constexpr std::string_view rawLoopReplacement =
        "        rr_rw_poll_control_file();\n"
        "#ifdef CYC_WITH_RECOMP_UI\n"
        "        if (!online && !open && !inactive && s_rr_rw_pending_trigger >= 0) {\n"
        "            int trig_secs = s_rr_rw_pending_trigger;\n"
        "            s_rr_rw_pending_trigger = -1;\n"
        "            if (trig_secs > 0) (void)cyc_state_ui_rewind_seconds(trig_secs);\n"
        "            else (void)cyc_state_ui_open(1);\n"
        "        }\n"
        "#else\n"
        "        if (!online && !open && !inactive && s_rr_rw_pending_trigger >= 0) {\n"
        "            int trig_secs = s_rr_rw_pending_trigger;\n"
        "            s_rr_rw_pending_trigger = -1;\n"
        "            if (trig_secs > 0) (void)rr_rw_rewind_seconds(trig_secs);\n"
        "            else (void)rr_rw_step_back();\n"
        "        }\n"
        "        s_rr_rw_active = !online && !open && !inactive &&\n"
        "                         rr_rewind_unlocked() && s_set.rewind_enabled && st.shortcut[CYC_SC_REWIND];\n"
        "        if (s_rr_rw_active) {\n"
        "            if (edge[CYC_SC_REWIND] || s_rr_rw_cooldown <= 0) {\n"
        "                rr_rw_step_back();\n"
        "                s_rr_rw_cooldown = 5;\n"
        "            } else {\n"
        "                --s_rr_rw_cooldown;\n"
        "            }\n"
        "        } else {\n"
        "            s_rr_rw_cooldown = 0;\n"
        "        }\n"
        "#endif\n"
        "        if (!s_rr_rw_active && (online || (!open && !inactive))) {";

    std::string normalized = normalizeLineEndings(source);
    std::optional<std::string> withLoop;
    if (normalized.find(pausedLoopAnchor) != std::string::npos) {
        withLoop = replaceUnique(normalized, pausedLoopAnchor, pausedLoopReplacement);
    } else {
        withLoop = replaceUnique(normalized, rawLoopAnchor, rawLoopReplacement);
    }
    if (!withLoop) return std::nullopt;

    constexpr std::string_view frameDoneAnchor = "            cyc_host_frame_done(++s_frames_done);";
    constexpr std::string_view frameDoneInsertion =
        "\n#ifndef CYC_WITH_RECOMP_UI\n"
        "            rr_rw_maybe_capture(s_frames_done);\n"
        "#endif";
    return insertAtUnique(*withLoop, frameDoneAnchor, frameDoneInsertion, false);
}

std::optional<std::string> patchRunnerStageOverlayUiHeader(std::string_view source) {
    constexpr std::string_view anchor = "bool cyc_state_ui_tetris_overlay_active(void);";
    constexpr std::string_view declaration =
        "\nvoid cyc_state_ui_stage_overlay(int active, const char *title, const char *objective);"
        "\nbool cyc_state_ui_stage_overlay_active(void);";
    return insertAtUnique(source, anchor, declaration, false);
}

std::optional<std::string> patchRunnerStageOverlayUi(std::string_view source) {
    constexpr std::string_view stateAnchor = "int tetris_overlay_goal = 10;\n";
    constexpr std::string_view state =
        "bool stage_overlay_active;\n"
        "char stage_overlay_title[128];\n"
        "char stage_overlay_objective[160];\n";
    auto withState = insertAtUnique(source, stateAnchor, state, false);
    if (!withState) return std::nullopt;
    constexpr std::string_view apiAnchor =
        "extern \"C\" bool cyc_state_ui_tetris_overlay_active(void) { return tetris_overlay_active; }\n";
    constexpr std::string_view api =
        "extern \"C\" void cyc_state_ui_stage_overlay(int active, const char *title, const char *objective) {\n"
        "    stage_overlay_active = active != 0;\n"
        "    std::snprintf(stage_overlay_title, sizeof(stage_overlay_title), \"%s\", title ? title : \"\");\n"
        "    std::snprintf(stage_overlay_objective, sizeof(stage_overlay_objective), \"%s\", objective ? objective : \"\");\n"
        "}\n"
        "extern \"C\" bool cyc_state_ui_stage_overlay_active(void) { return stage_overlay_active; }\n";
    auto withApi = insertAtUnique(*withState, apiAnchor, api, false);
    if (!withApi) return std::nullopt;
    constexpr std::string_view renderAnchor =
        "            if (font) ImGui::PopFont();\n"
        "        }\n"
        "        return;";
    constexpr std::string_view render =
        "            if (font) ImGui::PopFont();\n"
        "        } else if (stage_overlay_active) {\n"
        "            if (font) ImGui::PushFont(font);\n"
        "            ImGuiViewport *vp = ImGui::GetMainViewport();\n"
        "            ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + 22.f, vp->WorkPos.y + 22.f), ImGuiCond_Always);\n"
        "            ImGui::SetNextWindowBgAlpha(.86f);\n"
        "            ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(.035f,.055f,.085f,.90f));\n"
        "            ImGui::Begin(\"RETRO ROULETTE · STAGE\", nullptr,\n"
        "                ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |\n"
        "                ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |\n"
        "                ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs);\n"
        "            ImGui::TextColored(ImVec4(.77f,.95f,.42f,1.f), \"%s\", stage_overlay_title);\n"
        "            if (stage_overlay_objective[0])\n"
        "                ImGui::Text(\"%s\", stage_overlay_objective);\n"
        "            ImGui::End();\n"
        "            ImGui::PopStyleColor();\n"
        "            if (font) ImGui::PopFont();\n"
        "        }\n"
        "        return;";
    return replaceUnique(*withApi, renderAnchor, render);
}

std::optional<std::string> patchRunnerStageOverlayImgui(std::string_view source) {
    constexpr std::string_view anchor =
        "!cyc_state_ui_is_open() && !cyc_state_ui_tetris_overlay_active()) {";
    constexpr std::string_view replacement =
        "!cyc_state_ui_is_open() && !cyc_state_ui_tetris_overlay_active() &&\n"
        "        !cyc_state_ui_stage_overlay_active()) {";
    return replaceUnique(source, anchor, replacement);
}

std::optional<std::string> patchRunnerStageOverlayTcp(std::string_view source) {
    constexpr std::string_view setupAnchor = "static void tcp_setup(void)\n{";
    constexpr std::string_view handler =
        "#ifdef CYC_WITH_RECOMP_UI\n"
        "static void tcp_stage_overlay(int id, const char *line)\n"
        "{\n"
        "    bool active = false;\n"
        "    char title[128] = {0}, objective[160] = {0};\n"
        "    if (!cyc_tcp_bool(line, \"active\", &active) ||\n"
        "        !cyc_tcp_str(line, \"title\", title, sizeof(title)) ||\n"
        "        !cyc_tcp_str(line, \"objective\", objective, sizeof(objective))) {\n"
        "        cyc_tcp_err(id, \"stage_overlay: active, title, objective\");\n"
        "        return;\n"
        "    }\n"
        "    cyc_state_ui_stage_overlay(active ? 1 : 0, title, objective);\n"
        "    cyc_tcp_ok(id, NULL);\n"
        "}\n"
        "#endif\n\n";
    auto withHandler = insertAtUnique(source, setupAnchor, handler, true);
    if (!withHandler) return std::nullopt;
    constexpr std::string_view stateRegistration =
        "    cyc_tcp_register(\"tetris_overlay\", \"native Tetris timer and line goal overlay\", tcp_tetris_overlay);\n"
        "#endif";
    constexpr std::string_view registration =
        "    cyc_tcp_register(\"tetris_overlay\", \"native Tetris timer and line goal overlay\", tcp_tetris_overlay);\n"
        "    cyc_tcp_register(\"stage_overlay\", \"native stage title and objective overlay\", tcp_stage_overlay);\n"
        "#endif";
    return replaceUnique(*withHandler, stateRegistration, registration);
}

std::optional<std::string> patchRunnerIgnoreSigpipe(std::string_view source) {
    constexpr std::string_view includeAnchor = "#include <SDL.h>\n";
    constexpr std::string_view includeInsertion = "#ifndef _WIN32\n#include <signal.h>\n#endif\n";
    constexpr std::string_view mainAnchor = "int cyc_sdl_main(const char *title_in, int scale)\n{";
    constexpr std::string_view mainInsertion = "\n#ifndef _WIN32\n    signal(SIGPIPE, SIG_IGN);\n#endif";
    auto withInclude = insertAtUnique(source, includeAnchor, includeInsertion, false);
    if (!withInclude) return std::nullopt;
    return insertAtUnique(*withInclude, mainAnchor, mainInsertion, false);
}

std::optional<std::string> patchRunnerSavestateGate(std::string_view source) {
    constexpr std::string_view saveAnchor = "static bool save_state_slot(void)\n{";
    constexpr std::string_view saveReplacement =
        "static bool rr_savestates_unlocked(void)\n"
        "{\n"
        "    const char *v = getenv(\"RR_SAVESTATES_UNLOCKED\");\n"
        "    return v && v[0] == '1';\n"
        "}\n\n"
        "static bool save_state_slot(void)\n"
        "{\n"
        "    if (!rr_savestates_unlocked()) {\n"
        "        note(\"SAVE STATES LOCKED\", \"Unlock in 1337 menu\");\n"
        "        return false;\n"
        "    }";
    constexpr std::string_view loadAnchor = "static bool load_state_slot(void)\n{";
    constexpr std::string_view loadReplacement =
        "static bool load_state_slot(void)\n"
        "{\n"
        "    if (!rr_savestates_unlocked()) {\n"
        "        note(\"SAVE STATES LOCKED\", \"Unlock in 1337 menu\");\n"
        "        return false;\n"
        "    }";
    auto withSave = replaceUnique(source, saveAnchor, saveReplacement);
    if (!withSave) return std::nullopt;
    return replaceUnique(*withSave, loadAnchor, loadReplacement);
}
} // namespace rr
