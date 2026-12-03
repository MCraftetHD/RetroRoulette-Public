#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace rr {

/* ── Per-title patch scopes ────────────────────────────────────────────────
 *
 * The SNES and Genesis helpers derive a per-game fingerprint from the patches
 * they apply (see scripts/patch_scope.py). The NES runner is different: its
 * patches are C++ functions compiled into the launcher and applied to
 * NESRecomp's cyc_sdl.c at build time, so there is no source text to hash at
 * runtime. Each step therefore carries a revision string that is part of its
 * identity, and the table below is the one place that says which titles a step
 * is for.
 *
 * The payoff is the same: one console-wide integer (`kNesRunnerBuildVersion`)
 * used to retire all seventeen NES builds for any change, so repairing one
 * game's runner meant re-running the cycle host for every NES title. A step
 * scoped to one title now invalidates that title alone.
 *
 * Two rules, identical in spirit to the Python side:
 *
 *   *  An entry with no titles is CORE: it applies to every NES build, and
 *      changing its revision retires all of them. New steps default to CORE.
 *   *  The declared revision is the identity. Editing a step's code without
 *      bumping its revision keeps existing builds current -- the same
 *      obligation the old console-wide integer carried, just narrowed to the
 *      titles that step actually reaches.
 *
 * `kNesRunnerBuildVersion` stays as the whole-console lever, for an engine
 * change that genuinely affects every NES title.
 */

struct RunnerPatchScope {
    //: Stable key, used in the fingerprint and in rebuild reasons.
    std::string_view name;
    //: What the step does, for the reason text a person reads.
    std::string_view label;
    //: Bumped whenever the step's code changes; part of its identity.
    std::string_view revision;
    //: Titles this step reaches. Empty means every NES title.
    std::vector<std::string_view> titles;
};

//: Every step `prepareRunnerSource` applies, in the order it applies them.
const std::vector<RunnerPatchScope>& runnerPatchScopes();

//: True when `scope` applies to `title` (CORE scopes apply to everything).
bool runnerPatchApplies(const RunnerPatchScope& scope, std::string_view title);

//: The steps that reach `title`, in declaration order.
std::vector<const RunnerPatchScope*> runnerPatchStepsFor(std::string_view title);

//: 16 hex characters identifying everything `title`'s runner build contains.
//: `coreRevision` is kNesRunnerBuildVersion, so bumping it moves every title.
std::string runnerPatchFingerprint(std::string_view title, int coreRevision);

//: Names of the steps whose identity moved since `previous` was recorded, where
//: `previous` is the "name=identity" list a build reported. Empty when nothing
//: moved, so a caller can tell "same inputs" from "no information".
std::vector<std::string> runnerPatchChangedSteps(
    std::string_view title, int coreRevision,
    const std::vector<std::string>& previous);

//: The "name=identity" list a build records, so a later run can say what moved.
std::vector<std::string> runnerPatchIdentities(std::string_view title,
                                               int coreRevision);

} // namespace rr
