#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace rr {
// Remove the window host's unconditional fast-forward audio drop while leaving
// its bounded SDL queue policy intact. Returns nullopt for unknown source text.
std::optional<std::string> patchFastForwardAudio(std::string_view source);
// Add a TCP toggle that holds the last presented frame while emulation continues.
std::optional<std::string> patchRunnerVisualHold(std::string_view source);
// Add a TCP full-pause command that freezes guest frames and pauses SDL audio.
std::optional<std::string> patchRunnerFullPause(std::string_view source);
// Keep SDL gamepad input available when the always-on-top launcher panel owns focus.
std::optional<std::string> patchRunnerBackgroundControllerInput(std::string_view source);
// Do not let a RAM-cheat-only window schedule replace live controller input.
std::optional<std::string> patchWindowInputControllerPassthrough(std::string_view source);
// Dump CPU RAM ($0000-$07FF) and cart/WRAM ($6000-$7FFF) to RR_MEM_DUMP_DIR/last-game-ram.txt
// when the NES runner exits cleanly.
std::optional<std::string> patchRunnerExitRamDump(std::string_view source);
// Stretch the NES picture to fill its entire window (disable logical-size letterboxing and integer-scale borders).
std::optional<std::string> patchRunnerFillWindow(std::string_view source);
// Add full live audio controller (perceptual master volume, cross-game loudness normalization,
// per-game boost up to 300%, soft-knee limiter, live file polling, and TCP "audio" command).
std::optional<std::string> patchRunnerAudioController(std::string_view source);
} // namespace rr
