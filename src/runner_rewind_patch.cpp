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
    constexpr std::string_view declaration = "\nbool cyc_state_ui_rewind_seconds(int seconds);";
    return insertAtUnique(source, anchor, declaration, false);
}

std::optional<std::string> patchRunnerRewindStateUi(std::string_view source) {
    constexpr std::string_view anchor = "extern \"C\" bool cyc_state_ui_open(int rewind) {";
    constexpr std::string_view implementation =
        "extern \"C\" bool cyc_state_ui_rewind_seconds(int seconds) {\n"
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
    return insertAtUnique(source, anchor, implementation, true);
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
        "#ifdef CYC_WITH_RECOMP_UI\n"
        "static void tcp_rewind(int id, const char *line)\n"
        "{\n"
        "    long seconds = 0;\n"
        "    if (!cyc_tcp_long(line, \"seconds\", &seconds) || seconds < 1 || seconds > 60) {\n"
        "        cyc_tcp_err(id, \"rewind: seconds must be 1..60\");\n"
        "        return;\n"
        "    }\n"
        "    if (!cyc_state_ui_rewind_seconds((int)seconds)) {\n"
        "        cyc_tcp_err(id, \"rewind history is unavailable or too short\");\n"
        "        return;\n"
        "    }\n"
        "    cyc_tcp_ok(id, NULL);\n"
        "}\n"
        "#endif\n\n";
    constexpr std::string_view registration =
        "\n#ifdef CYC_WITH_RECOMP_UI\n"
        "    cyc_tcp_register(\"rewind\", \"restore a point this many seconds ago: seconds 1..60\", tcp_rewind);\n"
        "#endif";

    auto withHandler = insertAtUnique(source, setupAnchor, handler, true);
    if (!withHandler) return std::nullopt;
    return insertAtUnique(*withHandler, stateRegistration, registration, false);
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
} // namespace rr
