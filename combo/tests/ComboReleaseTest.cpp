// combo/tests/ComboReleaseTest.cpp
//
// Tests for the release-on-boss-kill setting's rules (combo/ComboRelease.h): which games a final-boss kill releases in
// each mode, with the saved record of bosses beaten and games released that survives a reload. Build and run: `cmake
// --build <dir> --target comboReleaseTest`, then run the exe; it exits 0 when every check passes.
#include <string>

#include "ComboRelease.h"
#include "ComboTestCheck.h"

namespace {

using ComboRelease::Mode;
using ComboRelease::Plan;

// The slot's saved record (the container's combo.completion and combo.released) and what the launcher does with a plan.
struct Slot {
    bool bossBeaten[2] = { false, false };
    bool released[2] = { false, false };
    bool inSeed[2] = { true, true };

    // The launcher reports the kill (every frame of the fade, so the caller may repeat it), then runs the plan.
    Plan Kill(Mode mode, int game) {
        bossBeaten[game] = true;
        const Plan plan = ComboRelease::PlanRelease(mode, game, bossBeaten, released, inSeed);
        for (int g = 0; g < 2; ++g) {
            released[g] = released[g] || plan.release[g];
        }
        return plan;
    }

    // Saving and loading the file again: the record is the whole state, so nothing changes.
    Slot Reloaded() const {
        return *this;
    }
};

std::string Games(const Plan& plan) {
    return std::string(plan.release[0] ? "oot" : "") + (plan.release[1] ? "mm" : "");
}

void TestTheSettingKeepsItsOldValues() {
    CHECK(ComboRelease::ModeOf(0) == Mode::kOff);
    CHECK(ComboRelease::ModeOf(1) == Mode::kPerGame); // the old checkbox's "on"
    CHECK(ComboRelease::ModeOf(2) == Mode::kBothBosses);
    CHECK(ComboRelease::ModeOf(-1) == Mode::kOff);
    CHECK(ComboRelease::ModeOf(3) == Mode::kOff);
}

void TestOffReleasesNothing() {
    Slot slot;
    CHECK(Games(slot.Kill(Mode::kOff, 0)).empty());
    CHECK(Games(slot.Kill(Mode::kOff, 1)).empty());
}

void TestPerGameReleasesThatGameOnly() {
    Slot slot;
    CHECK(Games(slot.Kill(Mode::kPerGame, 0)) == "oot");
    CHECK(!slot.released[1]);
    CHECK(Games(slot.Kill(Mode::kPerGame, 1)) == "mm");
}

void TestPerGameReleasesAGameOnce() {
    Slot slot;
    CHECK(Games(slot.Kill(Mode::kPerGame, 1)) == "mm");
    CHECK(Games(slot.Kill(Mode::kPerGame, 1)).empty()); // the boss reports again on later frames of the fade
    CHECK(Games(slot.Reloaded().Kill(Mode::kPerGame, 1)).empty());
}

void TestBothBossesWaitsForTheSecondBoss() {
    Slot slot;
    CHECK(Games(slot.Kill(Mode::kBothBosses, 0)).empty());
    CHECK(!slot.released[0] && !slot.released[1]);
    CHECK(Games(slot.Kill(Mode::kBothBosses, 1)) == "ootmm");
}

void TestBothBossesInEitherOrder() {
    Slot slot;
    CHECK(Games(slot.Kill(Mode::kBothBosses, 1)).empty());
    CHECK(Games(slot.Kill(Mode::kBothBosses, 0)) == "ootmm");
}

void TestBothBossesAcrossAReload() {
    Slot slot;
    CHECK(Games(slot.Kill(Mode::kBothBosses, 0)).empty());
    Slot after = slot.Reloaded(); // a save made before the second kill, loaded again
    CHECK(Games(after.Kill(Mode::kBothBosses, 1)) == "ootmm");
    Slot later = after.Reloaded(); // and a reload after the release
    CHECK(Games(later.Kill(Mode::kBothBosses, 1)).empty());
    CHECK(Games(later.Kill(Mode::kBothBosses, 0)).empty());
}

void TestBothBossesNeverReleasesTwice() {
    Slot slot;
    slot.Kill(Mode::kBothBosses, 0);
    CHECK(Games(slot.Kill(Mode::kBothBosses, 1)) == "ootmm");
    CHECK(Games(slot.Kill(Mode::kBothBosses, 1)).empty()); // every frame of the fade reports the kill
    CHECK(Games(slot.Kill(Mode::kBothBosses, 1)).empty());
}

void TestBothBossesCompletesAReleasePerGameStarted() {
    Slot slot;
    CHECK(Games(slot.Kill(Mode::kPerGame, 0)) == "oot");
    CHECK(Games(slot.Kill(Mode::kBothBosses, 1)) == "mm"); // the setting was changed between the kills
}

void TestAOneGameSeedNeedsItsOwnBossOnly() {
    Slot oot;
    oot.inSeed[1] = false;
    CHECK(Games(oot.Kill(Mode::kBothBosses, 0)) == "oot");
    Slot mm;
    mm.inSeed[0] = false;
    CHECK(Games(mm.Kill(Mode::kBothBosses, 1)) == "mm");
}

void TestTheModeChangedAfterBothBossesFellReleasesNothingUntilAKillIsReported() {
    Slot slot;
    slot.Kill(Mode::kOff, 0);
    slot.Kill(Mode::kOff, 1);
    // Nothing is queued without a kill report; the next report of either boss finds both beaten and releases both.
    CHECK(Games(slot.Kill(Mode::kBothBosses, 1)) == "ootmm");
}

void TestTheCollectingHalfLeavesOtherPlayersItemsAlone() {
    // A normal combo seed: the sentinel is the other game's item, and nothing is another player's.
    CHECK(ComboRelease::CollectedWithTheReleasedGame(true, false));
    // An Archipelago seed: the same sentinel stands for another player's item, which a release of one game must not
    // send.
    CHECK(!ComboRelease::CollectedWithTheReleasedGame(true, true));
    // A check holding an item of its own game is not collected by the other game's release.
    CHECK(!ComboRelease::CollectedWithTheReleasedGame(false, false));
    CHECK(!ComboRelease::CollectedWithTheReleasedGame(false, true));
}

void TestAReleaseGivesOnlyWhatIsThisSlotsAndAlwaysMarksTheCheck() {
    using ComboRelease::ReleaseGives;
    // (placed trap, foreign sentinel, foreign trap, another player's item)
    CHECK(ComboRelease::WhatAReleaseGives(false, false, false, false) ==
          ReleaseGives::kThisGame); // an item of the game
    CHECK(ComboRelease::WhatAReleaseGives(false, true, false, false) == ReleaseGives::kOtherGame); // the other game's
    CHECK(ComboRelease::WhatAReleaseGives(true, false, false, false) == ReleaseGives::kNothing);   // this slot's trap
    CHECK(ComboRelease::WhatAReleaseGives(false, true, true, false) ==
          ReleaseGives::kNothing); // a trap of the other game
    // An Archipelago seed: an Ocarina of Time location that holds another player's item, released by beating Ganon
    // under Per game. The release marks the check obtained (the client then sends it, and that player gets the item)
    // and gives this slot nothing; a trap among another player's items is theirs too.
    CHECK(ComboRelease::WhatAReleaseGives(false, true, false, true) == ReleaseGives::kNothing);
    CHECK(ComboRelease::WhatAReleaseGives(false, true, true, true) == ReleaseGives::kNothing);
    Slot slot;
    const Plan plan = slot.Kill(Mode::kPerGame, 0);
    CHECK(plan.release[0]); // every remaining Ocarina of Time location is in the release, whatever it holds
    CHECK(!plan.release[1]);
}

void TestTheMessagesCountChecks() {
    CHECK(ComboRelease::ReleasedCount(1) == "1 check");
    CHECK(ComboRelease::ReleasedCount(143) == "143 checks");
    CHECK(ComboRelease::ReleasedMessage(1) == "Released 1 check from");
}

} // namespace

int main() {
    TestTheSettingKeepsItsOldValues();
    TestOffReleasesNothing();
    TestPerGameReleasesThatGameOnly();
    TestPerGameReleasesAGameOnce();
    TestBothBossesWaitsForTheSecondBoss();
    TestBothBossesInEitherOrder();
    TestBothBossesAcrossAReload();
    TestBothBossesNeverReleasesTwice();
    TestBothBossesCompletesAReleasePerGameStarted();
    TestAOneGameSeedNeedsItsOwnBossOnly();
    TestTheModeChangedAfterBothBossesFellReleasesNothingUntilAKillIsReported();
    TestTheCollectingHalfLeavesOtherPlayersItemsAlone();
    TestAReleaseGivesOnlyWhatIsThisSlotsAndAlwaysMarksTheCheck();
    TestTheMessagesCountChecks();
    if (ComboTest::gFailures != 0) {
        std::cerr << ComboTest::gFailures << " of " << ComboTest::gChecks << " checks failed\n";
        return 1;
    }
    std::cout << "all " << ComboTest::gChecks << " checks passed\n";
    return 0;
}
