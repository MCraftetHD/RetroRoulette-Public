#include "runner_patch_scope.hpp"

#include <algorithm>
#include <cstdint>

namespace rr {
namespace {

/* The table is deliberately literal: a reader can answer "what does a Metroid
 * build contain?" without running anything, and a step added to
 * prepareRunnerSource without an entry here still builds -- it just counts as
 * CORE, which over-invalidates rather than silently under-invalidating. */
const std::vector<RunnerPatchScope> kScopes = {
    {"fast_forward_audio", "fast-forward audio", "audio-v2", {}},
    {"visual_hold", "visual hold", "visual-hold-v1", {}},
    {"full_pause", "full pause", "full-pause-v1", {}},
    {"background_controller_input", "background controller input", "bgpad-v1", {}},
    {"input_passthrough", "window input passthrough", "input-passthrough-v4", {}},
    {"rewind_tcp", "rewind TCP control", "rewind-tcp-v1", {}},
    {"native_rewind", "native rewind loop", "rewind-tcp-v1", {}},
    {"tetris_overlay_tcp", "Tetris overlay TCP", "tetris-overlay-v1", {}},
    {"stage_overlay_tcp", "stage overlay TCP", "stage-overlay-v1", {}},
    {"ignore_sigpipe", "SIGPIPE handling", "sigpipe-v1", {}},
    {"exit_ram_dump", "exit RAM dump", "sigpipe-v1", {}},
    {"fill_window", "window fill", "fill-window-v1", {}},
    {"savestate_gate", "savestate gate", "savestate-gate-v1", {}},
    {"audio_controller", "audio controller", "audio-controller-v1", {}},
    {"rewind_state_ui_header", "rewind UI header", "rewind-ui-v1", {}},
    {"rewind_state_ui", "rewind UI", "rewind-ui-v1", {}},
    {"tetris_overlay_ui", "Tetris overlay UI", "tetris-overlay-v1", {}},
    {"stage_overlay_ui", "stage overlay UI", "stage-overlay-v1", {}},
    {"tetris_overlay_imgui", "Tetris overlay ImGui", "tetris-overlay-v1", {}},
    {"stage_overlay_imgui", "stage overlay ImGui", "stage-overlay-v1", {}},
    /* Per-title player modules. These are the ones that used to make a
     * Punch-Out!! fix re-cycle every NES title's runner.
     *
     * Only titles `src/rom_catalog.cpp` actually accepts get an entry. Steps
     * for titles that are not in the catalog (Metroid, Excitebike, Ghosts'n
     * Goblins, ...) were carried in `buildFlavorFor`'s chain but can never be
     * built, so listing them here would claim a per-title scope that can never
     * apply -- and `tests/patch_scope_test.py` holds this table to the catalog. */
    {"player_pacman", "Pac-Man autostart", "pacman-autostart-v1", {"Pac-Man"}},
    {"player_dr_mario", "Dr. Mario autostart", "dr-mario-autostart-v1",
     {"Dr. Mario"}},
    {"player_super_mario_bros", "Super Mario Bros. world/level startup",
     "smb-autostart-v1-world-select-v1", {"Super Mario Bros."}},
    {"player_mario_yoshi", "Mario & Yoshi mode start", "mario-yoshi-mode-start-v1",
     {"Mario & Yoshi"}},
    {"player_punchout", "Punch-Out!! runtime opponent select",
     "punchout-runtime-opponent-select-v2", {"Mike Tyson’s Punch-Out!!"}},
    {"player_zelda2", "Zelda II stage select", "zelda2-stage-select-v3",
     {"Zelda II: The Adventure of Link"}},
    {"player_kirby", "Kirby's Adventure stage select", "kirby-stage-select-v1",
     {"Kirby’s Adventure"}},
    {"player_megaman1", "Mega Man stage select", "megaman1-stage-select-v1",
     {"Mega Man"}},
    {"player_megaman2", "Mega Man 2 stage select", "megaman2-stage-select-v2",
     {"Mega Man 2"}},
    {"player_megaman3", "Mega Man 3 stage select", "megaman3-stage-select-v2",
     {"Mega Man 3"}},
    {"player_megaman4", "Mega Man 4 stage select", "megaman4-stage-select-v1",
     {"Mega Man 4"}},
    {"player_megaman5", "Mega Man 5 stage select", "megaman5-stage-select-v1",
     {"Mega Man 5"}},
    {"player_megaman6", "Mega Man 6 stage select", "megaman6-stage-select-v2",
     {"Mega Man 6"}},
};

} // namespace

const std::vector<RunnerPatchScope>& runnerPatchScopes() { return kScopes; }

bool runnerPatchApplies(const RunnerPatchScope& scope, std::string_view title) {
    if (scope.titles.empty()) return true;
    return std::find(scope.titles.begin(), scope.titles.end(), title) !=
           scope.titles.end();
}

std::vector<const RunnerPatchScope*> runnerPatchStepsFor(std::string_view title) {
    std::vector<const RunnerPatchScope*> steps;
    for (const auto& scope : kScopes) {
        if (runnerPatchApplies(scope, title)) steps.push_back(&scope);
    }
    return steps;
}

namespace {

/* FNV-1a, 64 bit. A cryptographic digest is not needed -- nothing here is a
 * security boundary -- and this keeps the header dependency-free, which matters
 * because the launcher and its tests both link this. */
std::uint64_t fnv1a(std::string_view text, std::uint64_t seed = 0xcbf29ce484222325ull) {
    std::uint64_t hash = seed;
    for (unsigned char byte : text) {
        hash ^= static_cast<std::uint64_t>(byte);
        hash *= 0x100000001b3ull;
    }
    return hash;
}

std::string identityOf(const RunnerPatchScope& scope) {
    return std::string(scope.revision);
}

std::string hex16(std::uint64_t value) {
    static const char digits[] = "0123456789abcdef";
    std::string out(16, '0');
    for (int index = 15; index >= 0; --index) {
        out[static_cast<std::size_t>(index)] = digits[value & 0xFull];
        value >>= 4;
    }
    return out;
}

} // namespace

std::vector<std::string> runnerPatchIdentities(std::string_view title,
                                               int coreRevision) {
    std::vector<std::string> identities;
    for (const auto* scope : runnerPatchStepsFor(title)) {
        identities.push_back(std::string(scope->name) + "=" + identityOf(*scope));
    }
    identities.push_back("core_revision=" + std::to_string(coreRevision));
    return identities;
}

std::string runnerPatchFingerprint(std::string_view title, int coreRevision) {
    /* Sorted so the value cannot depend on the order the table happens to be
     * in, then seeded with the title so two titles with identical step sets
     * still key separate build directories. */
    std::vector<std::string> identities = runnerPatchIdentities(title, coreRevision);
    std::sort(identities.begin(), identities.end());
    std::uint64_t hash = fnv1a(title);
    for (const auto& identity : identities) {
        hash = fnv1a("|", fnv1a(identity, hash));
    }
    return hex16(hash);
}

std::vector<std::string> runnerPatchChangedSteps(
    std::string_view title, int coreRevision,
    const std::vector<std::string>& previous) {
    if (previous.empty()) return {};
    std::vector<std::string> changed;
    const std::vector<std::string> current = runnerPatchIdentities(title, coreRevision);
    for (const auto& entry : current) {
        if (std::find(previous.begin(), previous.end(), entry) == previous.end()) {
            const auto split = entry.find('=');
            changed.push_back(entry.substr(0, split));
        }
    }
    return changed;
}

} // namespace rr
