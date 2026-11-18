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
// SMB1 tracks world at $075F, displayed stage at $075C, and OperMode at $0770.
// Arm on selected gameplay; the displayed stage number changes on progression,
// while operation mode 02 marks completion of the current world.
class SuperMarioBrosClearDetector {
public:
    void reset(int selectedWorld, int selectedLevel) noexcept {
        selectedWorld_ = selectedWorld;
        selectedLevel_ = selectedLevel;
        armed_ = false;
        completed_ = false;
    }

    bool observe(int world, int level, int gameMode) noexcept {
        if (completed_) return false;
        if (!armed_) {
            if (world == selectedWorld_ && level == selectedLevel_ && gameMode == 0x01)
                armed_ = true;
            return false;
        }
        const bool stageAdvanced = world != selectedWorld_ || level != selectedLevel_;
        if (stageAdvanced && gameMode != 0x01 && gameMode != 0x02) return false;
        if (!stageAdvanced && gameMode != 0x02) return false;
        completed_ = true;
        return true;
    }

private:
    int selectedWorld_ = -1;
    int selectedLevel_ = -1;
    bool armed_ = false;
    bool completed_ = false;
};

// Castlevania documents $0018 = $0C as its scoring/map state, $0018 = $0F
// as the ending, and $0028 as the current stage. Require stage progression
// alongside the map state: doors/room changes stay in the same stage.
class CastlevaniaClearDetector {
public:
    void reset() noexcept {
        armed_ = false;
        completed_ = false;
        activeStage_ = -1;
        candidateStage_ = -1;
        clearSamples_ = 0;
    }

    bool observe(int systemState, int stage) noexcept {
        if (completed_) return false;
        if (systemState == 0x05) {
            armed_ = true;
            activeStage_ = stage;
            candidateStage_ = -1;
            clearSamples_ = 0;
            return false;
        }
        if (!armed_) return false;
        if (systemState == 0x0F) {
            if (++clearSamples_ < 2) return false;
            completed_ = true;
            return true;
        }
        if (systemState != 0x0C || stage == activeStage_) {
            candidateStage_ = -1;
            clearSamples_ = 0;
            return false;
        }
        if (candidateStage_ != stage) {
            candidateStage_ = stage;
            clearSamples_ = 1;
            return false;
        }
        if (++clearSamples_ < 2) return false;
        completed_ = true;
        return true;
    }

private:
    int activeStage_ = -1;
    int candidateStage_ = -1;
    int clearSamples_ = 0;
    bool armed_ = false;
    bool completed_ = false;
};

// Contra initializes $003B to zero for each selected stage. The documented
// boss-defeated flag becomes nonzero during its level-end routine; require two
// consecutive reads before advancing and reject samples from another stage.
class ContraClearDetector {
public:
    void reset(int selectedLevel) noexcept {
        selectedLevel_ = selectedLevel;
        armed_ = false;
        clearSamples_ = 0;
        completed_ = false;
    }

    bool observe(int currentLevel, int bossDefeated, bool activeGameplay) noexcept {
        if (completed_) return false;
        if (!activeGameplay || currentLevel < 0 || currentLevel > 7) return false;
        if (!armed_) {
            if (currentLevel == selectedLevel_ && bossDefeated == 0) armed_ = true;
            return false;
        }
        if (currentLevel != selectedLevel_) {
            completed_ = true;
            return true;
        }
        if (bossDefeated == 0) {
            clearSamples_ = 0;
            return false;
        }
        if (++clearSamples_ < 2) return false;
        completed_ = true;
        return true;
    }

private:
    int selectedLevel_ = -1;
    int clearSamples_ = 0;
    bool armed_ = false;
    bool completed_ = false;
};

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

// Dr. Mario keeps player 1's bottle in 128 bytes at $0400-$047F, one byte per
// cell, and a cell is a virus when it reads $D0, $D1 or $D2 -- yellow, red,
// blue. An empty cell is $FF and a capsule half is neither, so "how many
// viruses are left" is the count of $D0-$D2 bytes in that block. The ROM agrees
// on both halves: its own bottle template at $CF00 holds nothing but those four
// values, and its level generation puts 4 viruses on level 0, four more on each
// level after it and 84 on level 20.
//
// Two different moments are tracked here. `bottleEmpty()` is the count reaching
// zero on a stage that was armed by a real virus count -- the launcher holds its
// three seconds from there, which is the rule it was asked for. `cleared()` is
// that plus the game's own confirmation: $0316, the level byte, only moves on
// ($B2CF, `INC $0316`, one-player games, capped at $18) once the last virus is
// gone. A bottle emptied by a game over never levels up, so it cannot advance
// the run, and a virus dying mid-stage cannot either, because the level byte has
// not changed. The refill that follows a clear is expected and is not a reason
// to take either answer back.
class DrMarioClearDetector {
public:
    void reset() noexcept {
        armed_ = false;
        completed_ = false;
        bottleEmpty_ = false;
        baseLevel_ = -1;
    }

    // `level` is $0316, `viruses` the number of virus cells in $0400-$047F.
    // A negative count is a failed reading and is ignored.
    void observe(int level, int viruses) noexcept {
        if (completed_ || viruses < 0) return;
        if (viruses > 0) {
            if (!armed_) {
                armed_ = true;
                baseLevel_ = level;
            }
        } else if (armed_) {
            bottleEmpty_ = true;
        }
        // The refill of the next level still counts as confirmation: the level
        // byte moved on, which is the game's own clear.
        if (armed_ && bottleEmpty_ && level > baseLevel_) completed_ = true;
    }

    bool bottleEmpty() const noexcept { return bottleEmpty_; }
    bool cleared() const noexcept { return completed_; }

private:
    bool armed_ = false;
    bool completed_ = false;
    bool bottleEmpty_ = false;
    int baseLevel_ = -1;
};

} // namespace rr
