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

// Wario's Woods stores the selected/current round in $6291, menu scene in
// $6292, and the top-level engine state in $0054 (0 = title/menus, 2 = loading
// round, 3 = active gameplay, 5 = boss cutscene). After the launcher has
// confirmed the requested round is in active gameplay, exactly the next round
// value (with $0054 >= 2) is a game-owned progression signal. Requiring
// repeated reads filters transient RAM changes while keeping advancement
// responsive.
enum class WarioStartAction {
    None,
    PokeFileSelect,
    PokeRoundSelect,
    WaitRoundSelect,
    ReleaseHoldAndArm
};

inline WarioStartAction advanceWarioStartup(
    int& phase, int requestedRound, int actualRound, int scene, int topState) noexcept {
    if (phase >= 4 || actualRound != requestedRound) return WarioStartAction::None;
    // As soon as the engine enters round loading/gameplay ($0054 >= 2) — or
    // reaches scene $00 after phase 3 when $0054 hasn't arrived yet — release
    // the $6291 hold and arm completion detection immediately so manual Start/A
    // presses during menu transitions or the 1.8s delay never strand $6291 held.
    if (topState >= 2 || (phase == 3 && scene == 0x00 && topState < 0)) {
        phase = 4;
        return WarioStartAction::ReleaseHoldAndArm;
    }
    if (topState > 0) return WarioStartAction::None;
    if (phase == 0 && (scene == 0x01 || scene == 0x03)) {
        phase = 1;
        return WarioStartAction::PokeFileSelect;
    }
    if ((phase == 0 || phase == 1) && scene == 0x05) {
        phase = 2;
        return WarioStartAction::PokeRoundSelect;
    }
    if (phase == 0 && scene == 0x07) {
        phase = 2;
        return WarioStartAction::WaitRoundSelect;
    }
    return WarioStartAction::None;
}

class WarioRoundClearDetector {
public:
    void reset(int activeRound) noexcept {
        activeRound_ = activeRound;
        nextRoundSamples_ = 0;
        completed_ = false;
    }

    bool observe(int currentRound, int topState = 3) noexcept {
        if (completed_) return false;
        if (topState < 2 || currentRound != activeRound_ + 1) {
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

// Dr. Mario keeps the number of viruses left in $0324, in BCD, and the game
// itself decrements it every time a virus is destroyed ($943A-$944D; $A4 is the
// copy the routine works on and $0324 is the one the bottle reads back). The
// level is over the moment it reaches zero: the game erases the bottle and
// moves $0316 on. That was checked against this image in an emulator, not
// assumed -- level 0 starts at $04, level 5 at $24, level 12 at $52, level 20
// at $84, and a real virus kill takes $04 down to $03.
//
// The count alone is not enough, because a level being built also shows zero:
// in setup mode ($46 = $08) the viruses are placed one at a time and $0324
// counts 0, 1, 2, 3, 4 across consecutive frames. So the detector only counts
// zeros that are not in setup mode, needs two of them in a row (a setup zero
// lasts a single frame, a real clear leaves the bottle with no viruses for
// about a second), and only arms after it has seen the stage actually being
// played -- viruses on the board in play mode ($46 = $04). A game over cannot
// fire it either: the viruses are still on the board when the bottle fills.
class DrMarioClearDetector {
public:
    void reset() noexcept {
        armed_ = false;
        completed_ = false;
        bottleEmpty_ = false;
        zeroSamples_ = 0;
    }

    // `virusesLeft` is $0324 decoded from BCD (negative = a failed read),
    // `mode` is $46.
    void observe(int virusesLeft, int mode) noexcept {
        if (completed_ || virusesLeft < 0) return;
        if (virusesLeft > 0 && mode == 0x04) {
            armed_ = true;
            zeroSamples_ = 0;
            return;
        }
        if (!armed_) return;
        if (virusesLeft == 0 && mode != 0x08) {
            bottleEmpty_ = true;
            if (++zeroSamples_ >= 2) completed_ = true;
        } else {
            zeroSamples_ = 0;
        }
    }

    bool bottleEmpty() const noexcept { return bottleEmpty_; }
    bool cleared() const noexcept { return completed_; }

private:
    bool armed_ = false;
    bool completed_ = false;
    bool bottleEmpty_ = false;
    int zeroSamples_ = 0;
};

// Zelda II: The Adventure of Link (Europe PRG 2) tracks game mode in $0736
// ($0B = active side-view play, $05 = overworld), lives in $0700, boss/door
// lock in $0728, crystal count in $0794, keys in $0793, items in $0785..$078C,
// enemy slots in $00B6..$00BB, and enemy HP in $00C2..$00C7.
class Zelda2ClearDetector {
public:
    enum class Objective {
        EncounterExit,
        ItemPickup,
        BossDefeat,
        DarkLinkDefeat,
    };

    void reset(Objective objective, int itemIndex = -1) noexcept {
        objective_ = objective;
        itemIndex_ = itemIndex;
        armed_ = false;
        completed_ = false;
        armedLives_ = -1;
        clearSamples_ = 0;
    }

    bool observe(int gameMode, int lives, int bossLock, int enemy0State, int enemy0Hp,
                 int enemy5State, int itemByte) noexcept {
        if (completed_) return false;
        if (armed_ && lives < armedLives_) {
            // Link died; re-arm once gameplay resumes rather than treating
            // death-screen transitions as a stage clear.
            armed_ = false;
            clearSamples_ = 0;
            return false;
        }
        switch (objective_) {
        case Objective::EncounterExit:
            if (!armed_) {
                if (gameMode == 0x0B && lives > 0) {
                    armed_ = true;
                    armedLives_ = lives;
                    clearSamples_ = 0;
                }
                return false;
            }
            if (gameMode == 0x05) {
                if (++clearSamples_ >= 2) {
                    completed_ = true;
                    return true;
                }
            } else {
                clearSamples_ = 0;
            }
            return false;

        case Objective::ItemPickup:
            if (!armed_) {
                if (gameMode == 0x0B && lives > 0 && itemIndex_ >= 0 && (itemByte & 0x01) == 0) {
                    armed_ = true;
                    armedLives_ = lives;
                    clearSamples_ = 0;
                }
                return false;
            }
            if (gameMode == 0x0B && (itemByte & 0x01) != 0) {
                if (++clearSamples_ >= 2) {
                    completed_ = true;
                    return true;
                }
            } else {
                clearSamples_ = 0;
            }
            return false;

        case Objective::BossDefeat:
            if (!armed_) {
                if (gameMode == 0x0B && lives > 0 && bossLock == 0x01) {
                    armed_ = true;
                    armedLives_ = lives;
                    clearSamples_ = 0;
                }
                return false;
            }
            if (gameMode == 0x0B && (bossLock == 0x00 || bossLock >= 0x02 || enemy5State == 0x02)) {
                if (++clearSamples_ >= 2) {
                    completed_ = true;
                    return true;
                }
            } else {
                clearSamples_ = 0;
            }
            return false;

        case Objective::DarkLinkDefeat:
            if (!armed_) {
                if (gameMode == 0x0B && lives > 0 && bossLock == 0x02 && enemy0State == 0x01 && enemy0Hp > 0) {
                    armed_ = true;
                    armedLives_ = lives;
                    clearSamples_ = 0;
                }
                return false;
            }
            if ((gameMode == 0x0B && (enemy0State == 0x02 || enemy0State == 0x00 || enemy0Hp == 0)) ||
                (gameMode != 0x0B && lives >= armedLives_)) {
                if (++clearSamples_ >= 2) {
                    completed_ = true;
                    return true;
                }
            } else {
                clearSamples_ = 0;
            }
            return false;
        }
        return false;
    }

private:
    Objective objective_ = Objective::BossDefeat;
    int itemIndex_ = -1;
    bool armed_ = false;
    bool completed_ = false;
    int armedLives_ = -1;
    int clearSamples_ = 0;
};

class KirbyAdventureClearDetector {
public:
    void reset(int expectedWorld, int expectedStageInWorld) {
        expectedWorld_ = expectedWorld;
        expectedStageInWorld_ = expectedStageInWorld;
        armed_ = false;
        completed_ = false;
        clearSamples_ = 0;
    }

    // Kirby's Adventure sets $0558 (world 0..6), $0559 (stage 0..5, or 7 for
    // boss), and $055F ($FF on world hub, != $FF inside a stage). Bank 24 $A7FA
    // and Bank 63 $E507 mark clears with $CABE[X] = (1 << stage) in $0521+w
    // (normal stage), $0529+w (Big Switch stage), or $0531+w & $80 (boss).
    bool observe(int world, int stageInWorld, int roomHi, int stageBits, int switchBits, int bossBits) {
        if (completed_ || expectedWorld_ < 0 || expectedWorld_ > 6) return false;
        if (world < 0 || stageInWorld < 0 || roomHi < 0 ||
            stageBits < 0 || switchBits < 0 || bossBits < 0) {
            return false;
        }
        const bool isBoss = (expectedStageInWorld_ == 7);
        const int mask = isBoss ? 0x80 : (1 << expectedStageInWorld_);
        const int observedBits = isBoss ? bossBits : (stageBits | switchBits);
        if (!armed_) {
            if (world == expectedWorld_ && stageInWorld == expectedStageInWorld_ &&
                roomHi != 0xFF && (observedBits & mask) == 0) {
                armed_ = true;
                clearSamples_ = 0;
            }
            return false;
        }
        if ((observedBits & mask) != 0) {
            if (++clearSamples_ >= 2) {
                completed_ = true;
                return true;
            }
        } else {
            clearSamples_ = 0;
        }
        return false;
    }

    bool armed() const { return armed_; }
    bool cleared() const { return completed_; }

private:
    int expectedWorld_ = -1;
    int expectedStageInWorld_ = -1;
    bool armed_ = false;
    bool completed_ = false;
    int clearSamples_ = 0;
};

class MegaMan1ClearDetector {
public:
    void reset(int expectedStage) {
        expectedStage_ = expectedStage;
        armed_ = false;
        completed_ = false;
        clearSamples_ = 0;
    }

    // MM1 stores stage in $0031 (0..5 Robot Masters, 6..9 Wily Fortress) and
    // defeated Robot Master bits in $005D (bank 7 $C148 mask table).
    bool observe(int stage, int bossMask) {
        static constexpr int kBossMasks[6] = {0x20, 0x10, 0x02, 0x40, 0x04, 0x08};
        if (completed_ || expectedStage_ < 0 || expectedStage_ > 9 || stage < 0 || bossMask < 0)
            return false;
        const bool isRobotMaster = expectedStage_ < 6;
        const int mask = isRobotMaster ? kBossMasks[expectedStage_] : 0;
        if (!armed_) {
            if (stage == expectedStage_ && (!isRobotMaster || (bossMask & mask) == 0)) {
                armed_ = true;
                clearSamples_ = 0;
            }
            return false;
        }
        const bool clearedNow = isRobotMaster ? ((bossMask & mask) != 0) : (stage != expectedStage_);
        if (clearedNow) {
            if (++clearSamples_ >= 2) {
                completed_ = true;
                return true;
            }
        } else {
            clearSamples_ = 0;
        }
        return false;
    }

private:
    int expectedStage_ = -1;
    bool armed_ = false;
    bool completed_ = false;
    int clearSamples_ = 0;
};

class MegaMan2ClearDetector {
public:
    void reset(int expectedStage) {
        expectedStage_ = expectedStage;
        armed_ = false;
        completed_ = false;
        clearSamples_ = 0;
    }

    // MM2 stores stage in $002A (0..7 Robot Masters, 8..13 Wily Castle) and
    // defeated Robot Master bits in $009A (1 << stage).
    bool observe(int stage, int bossMask) {
        if (completed_ || expectedStage_ < 0 || expectedStage_ > 13 || stage < 0 || bossMask < 0)
            return false;
        const bool isRobotMaster = expectedStage_ < 8;
        const int mask = isRobotMaster ? (1 << expectedStage_) : 0;
        if (!armed_) {
            if (stage == expectedStage_ && (!isRobotMaster || (bossMask & mask) == 0)) {
                armed_ = true;
                clearSamples_ = 0;
            }
            return false;
        }
        const bool clearedNow = isRobotMaster ? ((bossMask & mask) != 0) : (stage != expectedStage_);
        if (clearedNow) {
            if (++clearSamples_ >= 2) {
                completed_ = true;
                return true;
            }
        } else {
            clearSamples_ = 0;
        }
        return false;
    }

private:
    int expectedStage_ = -1;
    bool armed_ = false;
    bool completed_ = false;
    int clearSamples_ = 0;
};

class MegaMan3ClearDetector {
public:
    void reset(int expectedStage) {
        expectedStage_ = expectedStage;
        armed_ = false;
        completed_ = false;
        clearSamples_ = 0;
    }

    // MM3 stores stage in $0022 (0..17) and exits its main stage loop at bank
    // $1E $CB4C when $0059 != 0 (Doc/Wily clear) or $0074 != 0 (Robot Master
    // clear), leaving death/Game Over on $003C.
    bool observe(int stage, int clearFlag59, int clearFlag74) {
        if (completed_ || expectedStage_ < 0 || expectedStage_ > 17 ||
            stage < 0 || clearFlag59 < 0 || clearFlag74 < 0)
            return false;
        if (!armed_) {
            if (stage == expectedStage_ && clearFlag59 == 0 && clearFlag74 == 0) {
                armed_ = true;
                clearSamples_ = 0;
            }
            return false;
        }
        if (clearFlag59 != 0 || clearFlag74 != 0) {
            if (++clearSamples_ >= 2) {
                completed_ = true;
                return true;
            }
        } else {
            clearSamples_ = 0;
        }
        return false;
    }

private:
    int expectedStage_ = -1;
    bool armed_ = false;
    bool completed_ = false;
    int clearSamples_ = 0;
};

class MegaMan4ClearDetector {
public:
    void reset(int expectedStage) {
        expectedStage_ = expectedStage;
        armed_ = false;
        completed_ = false;
        clearSamples_ = 0;
    }

    // MM4 stores stage in $0022 (0..15) and mode in $0030 (0x00 in gameplay;
    // 0x08/0x09/0x13 on stage clear / ending).
    bool observe(int stage, int mode) {
        if (completed_ || expectedStage_ < 0 || expectedStage_ > 15 || stage < 0 || mode < 0)
            return false;
        if (!armed_) {
            if (stage == expectedStage_ && mode == 0x00) {
                armed_ = true;
                clearSamples_ = 0;
            }
            return false;
        }
        if (mode == 0x08 || mode == 0x09 || mode == 0x13) {
            if (++clearSamples_ >= 2) {
                completed_ = true;
                return true;
            }
        } else {
            clearSamples_ = 0;
        }
        return false;
    }

private:
    int expectedStage_ = -1;
    bool armed_ = false;
    bool completed_ = false;
    int clearSamples_ = 0;
};

class MegaMan5ClearDetector {
public:
    void reset(int expectedStage) {
        expectedStage_ = expectedStage;
        armed_ = false;
        completed_ = false;
        clearSamples_ = 0;
    }

    // MM5 stores stage in $0026 (0..15) and mode in $0030 (0x00 in gameplay;
    // 0x10/0x23 on stage clear / ending).
    bool observe(int stage, int mode) {
        if (completed_ || expectedStage_ < 0 || expectedStage_ > 15 || stage < 0 || mode < 0)
            return false;
        if (!armed_) {
            if (stage == expectedStage_ && mode == 0x00) {
                armed_ = true;
                clearSamples_ = 0;
            }
            return false;
        }
        if (mode == 0x10 || mode == 0x23) {
            if (++clearSamples_ >= 2) {
                completed_ = true;
                return true;
            }
        } else {
            clearSamples_ = 0;
        }
        return false;
    }

private:
    int expectedStage_ = -1;
    bool armed_ = false;
    bool completed_ = false;
    int clearSamples_ = 0;
};

class MegaMan6ClearDetector {
public:
    void reset(int expectedStage) {
        expectedStage_ = expectedStage;
        armed_ = false;
        completed_ = false;
        clearSamples_ = 0;
    }

    // MM6 stores stage in $0051 (0..15) and sets $00F0 = 0x01 on stage clear.
    bool observe(int stage, int clearFlag) {
        if (completed_ || expectedStage_ < 0 || expectedStage_ > 15 || stage < 0 || clearFlag < 0)
            return false;
        if (!armed_) {
            if (stage == expectedStage_ && clearFlag == 0) {
                armed_ = true;
                clearSamples_ = 0;
            }
            return false;
        }
        if (clearFlag == 1) {
            if (++clearSamples_ >= 2) {
                completed_ = true;
                return true;
            }
        } else {
            clearSamples_ = 0;
        }
        return false;
    }

private:
    int expectedStage_ = -1;
    bool armed_ = false;
    bool completed_ = false;
    int clearSamples_ = 0;
};

class SonicClearDetector {
public:
    void reset(std::uint16_t startZoneAct,
               bool isFinalStage,
               bool isSonic3Family,
               bool isSonic1,
               std::uint16_t continuationZoneAct = 0xFFFFu) {
        startZoneAct_ = startZoneAct;
        isFinalStage_ = isFinalStage;
        isSonic3Family_ = isSonic3Family;
        isSonic1_ = isSonic1;
        continuationZoneAct_ = continuationZoneAct;
        armed_ = false;
        endingArmed_ = false;
        completed_ = false;
        clearSamples_ = 0;
        prevMode_ = 0;
    }

    bool isSonic1() const { return isSonic1_; }

    bool observe(std::uint8_t rawGameMode,
                 std::uint8_t zone,
                 std::uint8_t act,
                 bool sonic1ActClearActive = false) {
        if (completed_) return false;
        const std::uint8_t mode = static_cast<std::uint8_t>(rawGameMode & 0x7Fu);
        const std::uint16_t zoneAct =
            static_cast<std::uint16_t>((static_cast<std::uint16_t>(zone) << 8) | act);

        if (!armed_) {
            if (mode == 0x0Cu && zoneAct == startZoneAct_) {
                armed_ = true;
                prevMode_ = mode;
                clearSamples_ = 0;
            }
            return false;
        }

        // Ignore Sonic 3 / S&K / S3K Bonus Stages (Gumball, Glowing Spheres, Slots).
        if (isSonic3Family_ && zone >= 0x13u && zone <= 0x15u) {
            clearSamples_ = 0;
            prevMode_ = mode;
            return false;
        }

        // Ignore Title, Sega, Demo, and Continue screens.
        if (mode == 0x00u || mode == 0x04u || mode == 0x08u || mode == 0x14u) {
            clearSamples_ = 0;
            endingArmed_ = false;
            prevMode_ = mode;
            return false;
        }

        // Ignore Special Stages in Sonic 2 (0x10) and Sonic 3/S&K/S3K (0x34).
        if (mode == 0x34u || (!isSonic1_ && mode == 0x10u)) {
            clearSamples_ = 0;
            prevMode_ = mode;
            return false;
        }

        bool clearSignal = false;
        const bool isContinuationBoss =
            continuationZoneAct_ != 0xFFFFu && zoneAct == continuationZoneAct_;

        if (isSonic1_) {
            if ((mode == 0x0Cu || mode == 0x10u) &&
                (prevMode_ == 0x0Cu || prevMode_ == 0x10u) &&
                zoneAct != startZoneAct_ && !isContinuationBoss) {
                clearSignal = true;
            } else if (!isFinalStage_ && sonic1ActClearActive &&
                       mode == 0x0Cu && prevMode_ == 0x0Cu && zoneAct == startZoneAct_) {
                // Sonic 1 GotThroughAct (Obj3A at $FFFFD5C0) runs the ~10 s bonus tally
                // and post-tally wait before updating v_zone/v_act ($FFFE10/$FFFE11).
                clearSignal = true;
            }
        } else {
            if (mode == 0x0Cu && prevMode_ == 0x0Cu &&
                zoneAct != startZoneAct_ && !isContinuationBoss) {
                clearSignal = true;
            }
        }

        if (isFinalStage_ && (prevMode_ == 0x0Cu || endingArmed_) &&
            (mode == 0x18u || mode == 0x1Cu || mode == 0x20u)) {
            endingArmed_ = true;
            clearSignal = true;
        } else if (mode != 0x18u && mode != 0x1Cu && mode != 0x20u) {
            endingArmed_ = false;
        }

        prevMode_ = mode;
        if (clearSignal) {
            if (++clearSamples_ >= 2) {
                completed_ = true;
                return true;
            }
        } else {
            clearSamples_ = 0;
        }
        return false;
    }

    bool isArmed() const noexcept { return armed_; }

private:
    std::uint16_t startZoneAct_ = 0;
    bool isFinalStage_ = false;
    bool isSonic3Family_ = false;
    bool isSonic1_ = false;
    std::uint16_t continuationZoneAct_ = 0xFFFFu;
    bool armed_ = false;
    bool endingArmed_ = false;
    bool completed_ = false;
    int clearSamples_ = 0;
    std::uint8_t prevMode_ = 0;
};

// Ninja Gaiden (NES):
// - $0065: Ryu HP (0 during title/intro/cutscene/dead, 1..16 during active gameplay)
// - $006D: stage index (0..21 for the 22 stages; 22 after final boss)
// - $00BE: bit 7 ($80) is set when a stage exit or boss defeat triggers stage advance
// Arm once active gameplay on selectedStage is observed (hp in 1..16 and clearFlag bit 7 clear),
// disarm if the stage regresses below selectedStage (e.g. Game Over -> 0 or Act 6 -> $10),
// and report completion when bit 7 of $00BE rises or $006D advances above selectedStage
// for two consecutive polls.
class NinjaGaidenClearDetector {
public:
    void reset(int selectedStage) noexcept {
        selectedStage_ = selectedStage;
        advanceSamples_ = 0;
        armed_ = false;
        completed_ = false;
    }

    bool observe(int currentStage, int hp, int clearFlag) noexcept {
        if (completed_ || selectedStage_ < 0) return false;
        if (!armed_) {
            if (currentStage == selectedStage_ && hp > 0 && hp <= 0x10 && (clearFlag & 0x80) == 0) {
                armed_ = true;
                advanceSamples_ = 0;
            }
            return false;
        }
        if (currentStage < selectedStage_) {
            armed_ = false;
            advanceSamples_ = 0;
            return false;
        }
        if ((clearFlag & 0x80) != 0) {
            completed_ = true;
            return true;
        }
        if (currentStage > selectedStage_ && currentStage <= 22) {
            if (++advanceSamples_ >= 2) {
                completed_ = true;
                return true;
            }
        } else {
            advanceSamples_ = 0;
        }
        return false;
    }

    bool isArmed() const noexcept { return armed_; }

private:
    int selectedStage_ = -1;
    int advanceSamples_ = 0;
    bool armed_ = false;
    bool completed_ = false;
};

} // namespace rr
