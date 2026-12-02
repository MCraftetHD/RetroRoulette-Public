#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace rr {
std::optional<std::string> patchRunnerRewindStateUiHeader(std::string_view source);
std::optional<std::string> patchRunnerRewindStateUi(std::string_view source);
std::optional<std::string> patchRunnerRewindTcp(std::string_view source);
std::optional<std::string> patchRunnerNativeRewindLoop(std::string_view source);
std::optional<std::string> patchRunnerTetrisOverlayUiHeader(std::string_view source);
std::optional<std::string> patchRunnerTetrisOverlayUi(std::string_view source);
std::optional<std::string> patchRunnerTetrisOverlayImgui(std::string_view source);
std::optional<std::string> patchRunnerTetrisOverlayTcp(std::string_view source);
std::optional<std::string> patchRunnerStageOverlayUiHeader(std::string_view source);
std::optional<std::string> patchRunnerStageOverlayUi(std::string_view source);
std::optional<std::string> patchRunnerStageOverlayImgui(std::string_view source);
std::optional<std::string> patchRunnerStageOverlayTcp(std::string_view source);
std::optional<std::string> patchRunnerIgnoreSigpipe(std::string_view source);
std::optional<std::string> patchRunnerSavestateGate(std::string_view source);
} // namespace rr
