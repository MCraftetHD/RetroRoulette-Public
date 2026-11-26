#pragma once

#include <algorithm>
#include <string>

namespace rr {

inline constexpr int kDefaultRewindSeconds = 20;
inline constexpr int kMinRewindSeconds = 1;
inline constexpr int kMaxRewindSeconds = 60;
inline constexpr int kRewindSnapshotsPerSecond = 4;
inline constexpr int kRewindCaptureIntervalFrames = 15; // 60 Hz / 4 snapshots/sec

inline constexpr const char* kDefaultNesRewindPadBinding = "lefttrigger+";
inline constexpr const char* kDefaultSnesRewindPadBinding = "L2";

inline int clampRewindSeconds(int seconds) {
    return std::clamp(seconds, kMinRewindSeconds, kMaxRewindSeconds);
}

inline int rewindDepthForSeconds(int seconds) {
    return std::clamp(clampRewindSeconds(seconds) * kRewindSnapshotsPerSecond, 4, 240);
}

inline bool isValidNesRewindPadBinding(const std::string& value) {
    return value == "lefttrigger+" || value == "righttrigger+" ||
           value == "back+rightstick" || value == "leftshoulder" ||
           value == "rightshoulder" || value == "none";
}

inline bool isValidSnesRewindPadBinding(const std::string& value) {
    return value == "L2" || value == "R2" || value == "L1" ||
           value == "R1" || value == "none";
}

} // namespace rr
