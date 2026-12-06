#pragma once

#include <optional>
#include <string>
#include <string_view>

/* Retro Roulette viewer effects, applied inside the NESRecomp SDL runner.
 *
 * The launcher cannot post-process the gameplay picture: the runner is a
 * separate process with its own window, and the launcher never sees a frame.
 * So the effects live where the pixels are -- in `runner/cyc/cyc_sdl.c`, the
 * only place that holds the ARGB frame on its way to SDL.
 *
 * Three hooks, each an exact single-occurrence anchor so a pinned upstream that
 * moves fails closed rather than patching the wrong loop:
 *
 *   rr_fx_apply()      before `SDL_UpdateTexture`  -- pixel filters
 *   rr_fx_pace()       at `next += frame_ticks;`   -- slow motion
 *   rr_fx_input()      after the pad is evaluated  -- controller chaos
 *
 * Effects are presentation-only. `cyc_sdl.c` says of the menu and toast that
 * they are "drawn after the picture, never into cyc_frame_argb(), so
 * screenshots, --hash-out and every comparison see the machine's picture only",
 * and these follow the same rule: an effect must not corrupt a screenshot or
 * an accuracy comparison.
 *
 * Control comes from the file named by RR_EFFECTS_CONTROL_FILE, in the same
 * shape as RR_REWIND_CONTROL_FILE: a `seq=` counter that makes a write
 * idempotent, plus effect fields. The launcher owns the file; the runner only
 * reads it. Polling is divmod-gated like the rewind control file, and parsing
 * is on the caller's stack -- no allocation, no locks, no time syscalls beyond
 * a counter read.
 */
namespace rr {

/* One window name for a capture tool. The NES host derives its window title
 * from the ROM file's stem, so every cartridge is a different, unmatchable
 * name; RR_WINDOW_TITLE replaces it with a constant. This is the console the
 * setting silently used to skip. */
std::optional<std::string> patchRunnerWindowTitle(std::string_view source);

/* Pixel filters: heavy pixelation, ink splat, zoom, camera shake. Injected
 * before the frame reaches the texture. */
std::optional<std::string> patchRunnerPixelEffects(std::string_view source);

/* Slow motion: stretches the frame interval the presentation loop waits out. */
std::optional<std::string> patchRunnerSlowMotion(std::string_view source);

/* Controller chaos: inverts and swaps the eight NES pad bits after the pad is
 * evaluated and before it is handed to the machine. Fully reversible because
 * nothing latches -- the transform is a pure function of the held effect and
 * the frame's own buttons. */
std::optional<std::string> patchRunnerControllerChaos(std::string_view source);

/* The shared runtime: the control-file reader and the effect state. Inserted
 * once, before the presentation loop, and referenced by all three hooks. */
std::optional<std::string> patchRunnerEffectsRuntime(std::string_view source);

} // namespace rr
