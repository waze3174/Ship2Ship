// combo/tests/ComboSaveCutsceneTest.cpp
//
// Tests for loading an OoT save that was written while one of a scene's own cutscenes played (combo/rando/
// ComboSaveCutscene.h): such a save loads with no cutscene, apart from a new file's intro. Build and run: `cmake
// --build <dir> --target comboSaveCutsceneTest`, then run the exe; it exits 0 when every check passes.
#include <cstdint>
#include <initializer_list>

#include "ComboTestCheck.h"
#include "rando/ComboSaveCutscene.h"

namespace {

constexpr bool kNewFileStart = true;
constexpr bool kElsewhere = false;

// A slot after the goal: an Archipelago grant saved OoT during Zelda's farewell, at
// ENTR_CUTSCENE_MAP_0 (0xA0) with cutsceneIndex 0xFFF8. Loaded at Ganon's Tower with that index, it voided out forever.
void TestZeldasFarewellLoadsWithNoCutscene() {
    CHECK(ComboSave_CaughtInCutscene(0xFFF8, kElsewhere));
    CHECK(ComboSave_CutsceneToLoad(0xFFF8, kElsewhere) == COMBO_SAVE_NO_CUTSCENE);
}

// Every index OoT's ending moves on (z_boss_ganon2.c, the z_demo.c terminators): an item may arrive in any of them.
void TestEveryEndingIndexLoadsWithNoCutscene() {
    for (int32_t cutscene = 0xFFF0; cutscene <= 0xFFFA; ++cutscene) {
        CHECK(ComboSave_CaughtInCutscene(cutscene, kElsewhere));
        CHECK(ComboSave_CutsceneToLoad(cutscene, kElsewhere) == COMBO_SAVE_NO_CUTSCENE);
    }
}

// A new file holds its intro until it is first played (Sram_InitSave), at Link's house or, with the randomizer's
// shuffled spawns, at no entrance yet: the intro still plays.
void TestNewFileKeepsItsIntro() {
    CHECK(!ComboSave_CaughtInCutscene(COMBO_SAVE_NEW_FILE_INTRO, kNewFileStart));
    CHECK(ComboSave_CutsceneToLoad(COMBO_SAVE_NEW_FILE_INTRO, kNewFileStart) == COMBO_SAVE_NEW_FILE_INTRO);
}

// The same index anywhere else is one of the ending's (the Gerudo Fortress shot of the credits) or Nocturne's.
void TestIntroIndexElsewhereLoadsWithNoCutscene() {
    CHECK(ComboSave_CaughtInCutscene(COMBO_SAVE_NEW_FILE_INTRO, kElsewhere));
    CHECK(ComboSave_CutsceneToLoad(COMBO_SAVE_NEW_FILE_INTRO, kElsewhere) == COMBO_SAVE_NO_CUTSCENE);
}

// Play_Init clears a starting cutscene's marker itself: such a save already loads as usual, and is left alone.
void TestStartingCutsceneIsLeftToPlayInit() {
    CHECK(!ComboSave_CaughtInCutscene(COMBO_SAVE_CUTSCENE_STARTING, kElsewhere));
    CHECK(ComboSave_CutsceneToLoad(COMBO_SAVE_CUTSCENE_STARTING, kElsewhere) == COMBO_SAVE_CUTSCENE_STARTING);
}

// A save made in normal play is untouched, wherever it was made.
void TestNormalPlayIsUntouched() {
    for (const int32_t cutscene : { 0, 1, 0x8000, 0xFFEF }) {
        for (const bool newFileStart : { kNewFileStart, kElsewhere }) {
            CHECK(!ComboSave_CaughtInCutscene(cutscene, newFileStart));
            CHECK(ComboSave_CutsceneToLoad(cutscene, newFileStart) == cutscene);
        }
    }
}

// Indices no cutscene of the game uses (z_demo.c sets 0xFFF0 to 0xFFFA, and 0xFFFD is the marker above).
void TestIndicesPastTheGamesLoadWithNoCutscene() {
    for (const int32_t cutscene : { 0xFFFB, 0xFFFC, 0xFFFE, 0xFFFF }) {
        CHECK(ComboSave_CaughtInCutscene(cutscene, kNewFileStart));
        CHECK(ComboSave_CutsceneToLoad(cutscene, kNewFileStart) == COMBO_SAVE_NO_CUTSCENE);
    }
}

} // namespace

int main() {
    TestZeldasFarewellLoadsWithNoCutscene();
    TestEveryEndingIndexLoadsWithNoCutscene();
    TestNewFileKeepsItsIntro();
    TestIntroIndexElsewhereLoadsWithNoCutscene();
    TestStartingCutsceneIsLeftToPlayInit();
    TestNormalPlayIsUntouched();
    TestIndicesPastTheGamesLoadWithNoCutscene();

    if (ComboTest::gFailures != 0) {
        std::cerr << ComboTest::gFailures << " of " << ComboTest::gChecks << " checks FAILED\n";
        return 1;
    }
    std::cout << "comboSaveCutsceneTest: all " << ComboTest::gChecks << " checks passed\n";
    return 0;
}
