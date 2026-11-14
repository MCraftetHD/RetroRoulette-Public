#pragma once

namespace rr {

// Pac-Man's remaining-pellet byte is only meaningful after the selected maze
// has initialized. Require a plausible nonzero pellet count before accepting
// stable zeros, so title/transition RAM cannot look like a clear.
class PacManClearDetector {
public:
    void reset(int selectedLevel) noexcept {
        selectedLevel_ = selectedLevel;
        armed_ = false;
        zeroSamples_ = 0;
        completed_ = false;
    }

    bool observe(int currentLevel, int pelletsRemaining) noexcept {
        if (completed_) return false;
        if (currentLevel != selectedLevel_) {
            armed_ = false;
            zeroSamples_ = 0;
            return false;
        }
        if (pelletsRemaining > 244) {
            armed_ = false;
            zeroSamples_ = 0;
            return false;
        }
        if (pelletsRemaining > 0) {
            armed_ = true;
            zeroSamples_ = 0;
            return false;
        }
        if (!armed_) return false;
        if (++zeroSamples_ < 3) return false;
        completed_ = true;
        return true;
    }

private:
    int selectedLevel_ = -1;
    int zeroSamples_ = 0;
    bool armed_ = false;
    bool completed_ = false;
};

// Wario's Woods stores the selected/current round in $6291. After the
// launcher has confirmed the requested round is in active gameplay, exactly
// the next round value is a game-owned progression signal. Requiring repeated
// reads filters transient RAM changes while keeping advancement responsive.
class WarioRoundClearDetector {
public:
    void reset(int activeRound) noexcept {
        activeRound_ = activeRound;
        nextRoundSamples_ = 0;
        completed_ = false;
    }

    bool observe(int currentRound) noexcept {
        if (completed_) return false;
        if (currentRound != activeRound_ + 1) {
            nextRoundSamples_ = 0;
            return false;
        }
        if (++nextRoundSamples_ < 2) return false;
        completed_ = true;
        return true;
    }

private:
    int activeRound_ = -1;
    int nextRoundSamples_ = 0;
    bool completed_ = false;
};

// Yoshi's Cookie uses mode $03D9 = $0F for the explicit stage-clear scene.
// Arm only after gameplay has been seen for the selected round/stage.
class YoshiCookieClearDetector {
public:
    void reset(int selectedRound, int selectedStage) noexcept {
        selectedRound_ = selectedRound;
        selectedStage_ = selectedStage;
        clearSamples_ = 0;
        armed_ = false;
        completed_ = false;
    }

    bool observe(int currentRound, int currentStage, int mode) noexcept {
        if (completed_) return false;
        if (!armed_) {
            if (currentRound == selectedRound_ && currentStage == selectedStage_ && mode == 0x02)
                armed_ = true;
            return false;
        }
        if (mode != 0x0F) {
            clearSamples_ = 0;
            return false;
        }
        if (++clearSamples_ < 2) return false;
        completed_ = true;
        return true;
    }

private:
    int selectedRound_ = -1;
    int selectedStage_ = -1;
    int clearSamples_ = 0;
    bool armed_ = false;
    bool completed_ = false;
};

} // namespace rr
