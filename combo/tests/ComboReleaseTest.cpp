// combo/tests/ComboReleaseTest.cpp
//
// Tests for the release-on-boss-kill setting's rules (combo/ComboRelease.h): which games a final-boss kill releases in
// each mode, with the saved record of bosses beaten and games released that survives a reload. Build and run: `cmake
// --build <dir> --target comboReleaseTest`, then run the exe; it exits 0 when every check passes.
#include <string>
#include <vector>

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
    const auto gives = [](bool placedTrap, bool sentinel, bool foreignTrap, bool otherPlayers, bool otherPlayersTrap) {
        return ComboRelease::WhatAReleaseGives(placedTrap, sentinel, foreignTrap, otherPlayers, otherPlayersTrap);
    };
    // A normal combo seed: an item of the game is given, one of the other game is delivered there, this slot's own trap
    // is marked and never sprung.
    CHECK(gives(false, false, false, false, false) == ReleaseGives::kThisGame);
    CHECK(gives(false, true, false, false, false) == ReleaseGives::kOtherGame);
    CHECK(gives(true, false, false, false, false) == ReleaseGives::kMarkOnly);
    CHECK(gives(false, true, true, false, false) == ReleaseGives::kMarkOnly);
    // An Archipelago seed: an Ocarina of Time location that holds another player's item, released by beating Ganon
    // under Per game. The release marks it obtained (the client sends it and that player gets the item) and gives this
    // slot nothing.
    CHECK(gives(false, true, false, true, false) == ReleaseGives::kMarkOnly);
    // Another player's trap is not released: the check stays unchecked, for the player to pick up by hand.
    CHECK(gives(false, true, false, true, true) == ReleaseGives::kSkip);
    // Only items that are this slot's are given.
    CHECK(ComboRelease::ReleaseGivesAnItem(ReleaseGives::kThisGame));
    CHECK(ComboRelease::ReleaseGivesAnItem(ReleaseGives::kOtherGame));
    CHECK(!ComboRelease::ReleaseGivesAnItem(ReleaseGives::kMarkOnly));
    CHECK(!ComboRelease::ReleaseGivesAnItem(ReleaseGives::kSkip));
    Slot slot;
    const Plan plan = slot.Kill(Mode::kPerGame, 0);
    CHECK(plan.release[0]); // every remaining Ocarina of Time location is in the release, whatever it holds
    CHECK(!plan.release[1]);
}

// A save that reads a check's item as MM's ConvertItem does: a heart piece at a check already obtained is one the
// player has (IsItemObtainable), so it comes out as junk; a progressive sword comes out as the tier after the one held.
struct FakeSave {
    int swordTier = 0;
    std::vector<std::string> given;
    std::vector<std::string> delivered;
};

struct FakeCheck {
    std::string placed;
    bool obtained = false;
};

std::string Resolve(const FakeSave& save, const FakeCheck& check) {
    if (check.placed == "Heart Piece") {
        return check.obtained ? "Junk" : "Heart Piece";
    }
    if (check.placed == "Progressive Sword") {
        return check.obtained ? "Junk" : "Sword " + std::to_string(save.swordTier + 1);
    }
    return check.placed;
}

void Release(FakeSave& save, FakeCheck& check, ComboRelease::ReleaseGives gives) {
    ComboRelease::ReleaseOneCheck(
        gives, [&] { return Resolve(save, check); }, [&] { check.obtained = true; },
        [&](const std::string& item) {
            save.given.push_back(item);
            save.swordTier += item.rfind("Sword ", 0) == 0 ? 1 : 0;
        },
        [&] { save.delivered.push_back(check.placed); });
}

void TestAReleasedCheckGivesWhatPickingItUpWould() {
    using ComboRelease::ReleaseGives;
    // A released heart piece arrives as a heart piece, not as the junk an obtained check's heart piece reads as.
    FakeSave save;
    FakeCheck heartPiece{ "Heart Piece" };
    Release(save, heartPiece, ReleaseGives::kThisGame);
    CHECK(heartPiece.obtained);
    CHECK(save.given == std::vector<std::string>{ "Heart Piece" });
    // A release gives many in one go, each against the save as the ones before it left it.
    FakeCheck first{ "Progressive Sword" };
    FakeCheck second{ "Progressive Sword" };
    Release(save, first, ReleaseGives::kThisGame);
    Release(save, second, ReleaseGives::kThisGame);
    CHECK((save.given == std::vector<std::string>{ "Heart Piece", "Sword 1", "Sword 2" }));
    CHECK(first.obtained && second.obtained);
    CHECK(save.delivered.empty());
}

void TestAReleasedCheckIsMarkedWhateverItHolds() {
    using ComboRelease::ReleaseGives;
    FakeSave save;
    FakeCheck otherGame{ "Hookshot (OoT)" };
    Release(save, otherGame, ReleaseGives::kOtherGame);
    CHECK(otherGame.obtained);
    CHECK(save.delivered == std::vector<std::string>{ "Hookshot (OoT)" });
    // Another player's item and this slot's own trap: marked (the client sends the check), nothing given or sent.
    FakeCheck othersItem{ "Someone's Sword" };
    Release(save, othersItem, ReleaseGives::kMarkOnly);
    FakeCheck trap{ "Trap" };
    Release(save, trap, ReleaseGives::kMarkOnly);
    // Another player's trap: a release never takes one (IsReleasable), but the catch-up hands over one the server
    // already holds, and the save has to count it checked too.
    FakeCheck othersTrap{ "Someone's Trap" };
    Release(save, othersTrap, ReleaseGives::kSkip);
    CHECK(othersItem.obtained && trap.obtained && othersTrap.obtained);
    CHECK(save.given.empty());
    CHECK(save.delivered.size() == 1);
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
    TestAReleasedCheckGivesWhatPickingItUpWould();
    TestAReleasedCheckIsMarkedWhateverItHolds();
    TestTheMessagesCountChecks();
    if (ComboTest::gFailures != 0) {
        std::cerr << ComboTest::gFailures << " of " << ComboTest::gChecks << " checks failed\n";
        return 1;
    }
    std::cout << "all " << ComboTest::gChecks << " checks passed\n";
    return 0;
}
