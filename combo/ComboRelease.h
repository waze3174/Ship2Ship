// combo/ComboRelease.h
//
// ComboShip: "Release checks on boss kill". With gCombo.ReleaseOnBossKill on, beating a game's final boss hands the
// player every check of that game that is still uncollected, all at once and silently. The launcher
// (Combo_ReleaseGameChecks) decides when; each game's SOH_/MM_ReleaseRemainingChecks does the giving. As Archipelago
// collects a finished world's items, the other game's checks holding the released game's items are collected too, by
// that game's SOH_/MM_ReleaseForeignChecks. This header holds what the launcher and both games agree on. Header-only
// and std only. Deviation record: docs/deviations/rando.md "Release checks on boss kill".
#pragma once

#include <string>

namespace ComboRelease {

// Play-time setting (off by default). Deliberately outside gCombo.Rando.*, which is seed-bound: the owner's
// current seed gets it with no new seed. It was an on/off box before it had three values, so 0 is still off and 1 still
// releases a game's checks when its own boss falls.
inline constexpr const char* kSettingCVar = "gCombo.ReleaseOnBossKill";

enum class Mode {
    kOff = 0,
    kPerGame = 1,    // beating Ganon releases Ocarina of Time's remaining checks, beating Majora Majora's Mask's
    kBothBosses = 2, // nothing is released until both bosses are beaten; then both games' remaining checks are
};
inline constexpr int kModeCount = 3;

inline Mode ModeOf(int cvarValue) {
    return cvarValue >= 0 && cvarValue < kModeCount ? static_cast<Mode>(cvarValue) : Mode::kOff;
}

// Which games' remaining checks a final-boss kill releases. `bossBeaten`: each game's final boss has fallen (the kill
// that is being reported included). `released`: the games already released. `inSeed`: the games the seed plays (both,
// or one for a one-game seed). Games are indexed 0 = Ocarina of Time, 1 = Majora's Mask.
struct Plan {
    bool release[2] = { false, false };
};

inline Plan PlanRelease(Mode mode, int killedGame, const bool bossBeaten[2], const bool released[2],
                        const bool inSeed[2]) {
    Plan plan;
    if (mode == Mode::kPerGame) {
        plan.release[killedGame] = !released[killedGame];
    } else if (mode == Mode::kBothBosses) {
        bool every = true;
        for (int game = 0; game < 2; ++game) {
            every = every && (!inSeed[game] || bossBeaten[game]);
        }
        for (int game = 0; every && game < 2; ++game) {
            plan.release[game] = inSeed[game] && !released[game];
        }
    }
    return plan;
}

// Return value of SOH_/MM_ReleaseRemainingChecks and SOH_/MM_ReleaseForeignChecks when the game could not release (no
// rando save loaded, or not the slot's).
inline constexpr int kCannotRelease = -1;

// Key under the container's "combo" section: {"oot": bool, "mm": bool}, set once a game's checks were released.
inline constexpr const char* kReleasedContainerKey = "released";

inline constexpr const char* kOotName = "Ocarina of Time";
inline constexpr const char* kMmName = "Majora's Mask";

// What releasing one check does. A release marks every remaining check obtained whatever it holds, another player's
// item included (in an Archipelago file the mark is what sends the check, and the other player gets the item: that is
// what a release is), except another player's trap: that one stays unchecked, for the player to pick up by hand. A trap
// of this slot's own is marked and never sprung. An item of this slot's own game is given, one of the other game is
// delivered there, and another player's is theirs, so only marked.
enum class ReleaseGives { kSkip, kMarkOnly, kThisGame, kOtherGame };

inline ReleaseGives WhatAReleaseGives(bool placedTrap, bool foreignSentinel, bool foreignTrap, bool otherPlayersItem,
                                      bool otherPlayersTrap) {
    if (otherPlayersTrap) {
        return ReleaseGives::kSkip;
    }
    if (placedTrap) {
        return ReleaseGives::kMarkOnly;
    }
    if (!foreignSentinel) {
        return ReleaseGives::kThisGame;
    }
    return foreignTrap || otherPlayersItem ? ReleaseGives::kMarkOnly : ReleaseGives::kOtherGame;
}

inline bool ReleaseGivesAnItem(ReleaseGives gives) {
    return gives == ReleaseGives::kThisGame || gives == ReleaseGives::kOtherGame;
}

// Releases one check that a release or a catch-up took, in a pickup's order: an item of this game is worked out while
// the check is still unobtained, then the check is marked (so nothing can queue it again), then the item is handed
// over. A game reads the item of a check already obtained as one already given: MM's IsItemObtainable turns the heart
// piece, container, small key, stray fairy, token, bottle, Saria's Song, Triforce piece or progressive item of an
// obtained check into junk. Whatever it holds, the check ends marked. `resolve()` returns the item, `mark()` marks the
// check, `give(item)` gives it, `deliver()` sends an item of the other game there.
template <class Resolve, class Mark, class Give, class Deliver>
void ReleaseOneCheck(ReleaseGives gives, Resolve resolve, Mark mark, Give give, Deliver deliver) {
    if (gives != ReleaseGives::kThisGame) {
        mark();
        if (gives == ReleaseGives::kOtherGame) {
            deliver();
        }
        return;
    }
    const auto item = resolve();
    mark();
    give(item);
}

// Whether the collecting half of a release takes a check of the other game: it holds the released game's item (the
// foreign sentinel) and the item is this slot's own. In an Archipelago seed another player's item is the same sentinel,
// and is not the released game's to send.
inline bool CollectedWithTheReleasedGame(bool holdsForeignSentinel, bool holdsOtherPlayersItem) {
    return holdsForeignSentinel && !holdsOtherPlayersItem;
}

inline std::string ReleasedCount(int count) {
    return std::to_string(count) + (count == 1 ? " check" : " checks");
}

// The one notification a release raises, e.g. "Released 143 checks from" + "Ocarina of Time".
inline std::string ReleasedMessage(int count) {
    return "Released " + std::to_string(count) + (count == 1 ? " check from" : " checks from");
}

} // namespace ComboRelease
