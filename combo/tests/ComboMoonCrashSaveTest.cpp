// combo/tests/ComboMoonCrashSaveTest.cpp
//
// Tests for Majora's Mask's moon crash saves (combo/rando/ComboMoonCrashSave.h): every randomizer save writes the
// end-of-cycle save on a crash, and a save written while the moon crashed (the crash's read-back, and a load on
// entering MM at the crash's own cutscene) starts the new cycle instead of a fourth day. Build and run:
// `cmake --build <dir> --target comboMoonCrashSaveTest`, then run the exe; it exits 0 when every check passes.
#include <cstdint>
#include <initializer_list>

#include "ComboTestCheck.h"
#include "rando/ComboMoonCrashSave.h"

namespace {

constexpr bool kAtMoonCrashCutscene = true;
constexpr bool kElsewhere = false;

// Interface_StartMoonCrash (z_parameter.c) sets these for the crash's own cutscene; an item arriving during it writes
// them into the save the fire wall reads back.
constexpr int32_t kMoonCrashDay = 4;
// The ending's "Dawn of a New Day" (z_demo.c) stores day 9, which CURRENT_DAY reads as 4.
constexpr int32_t kDawnOfANewDay = 9;

constexpr bool kSettingOn = true;
constexpr bool kSettingOff = false;
constexpr bool kRandoSave = true;
constexpr bool kVanillaSave = false;

// A randomizer save goes back to the dawn of the first day on every crash, as after the Song of Time, with Save on Moon
// Crash off too. The seed's logic is no input: a No Logic seed saves like a glitchless one.
void TestRandoSaveAlwaysSavesOnMoonCrash() {
    CHECK(ComboMmSave_EndOfCycleOnMoonCrash(kSettingOff, kRandoSave));
    CHECK(ComboMmSave_EndOfCycleOnMoonCrash(kSettingOn, kRandoSave));
}

// A vanilla Majora's Mask or back-to-back save follows Save on Moon Crash, as in 2S2H.
void TestVanillaSaveFollowsTheSetting() {
    CHECK(ComboMmSave_EndOfCycleOnMoonCrash(kSettingOn, kVanillaSave));
    CHECK(!ComboMmSave_EndOfCycleOnMoonCrash(kSettingOff, kVanillaSave));
}

// An item during the crash: the read-back finds day 4, and starts the new cycle Sram_SaveEndOfCycle would have.
void TestItemDuringTheCrashStartsTheNewCycle() {
    CHECK(ComboMmSave_ReadBackCaughtInMoonCrash(kMoonCrashDay));
    const ComboMmCycleClock clock = ComboMmSave_NewCycleClock();
    CHECK(clock.day == 0);
    CHECK(clock.eventDayCount == 0);
    CHECK(clock.time == 0x4000 - 1); // CLOCK_TIME(6, 0) - 1: the dawn of the first day comes next
}

// The save the crash meant to read back: day 0 (the end-of-cycle save), day 1 (the first cycle's save on entering Clock
// Town), or a mid-cycle write from before the crash. The read-back leaves each of them alone.
void TestNewCycleAndEarlierSavesAreReadBackAsTheyAre() {
    for (const int32_t day : { 0, 1, 2, 3 }) {
        CHECK(!ComboMmSave_ReadBackCaughtInMoonCrash(day));
    }
}

// CURRENT_DAY is the day modulo 5, so the ending's day 9 is the crash's day too: no cycle starts from it.
void TestEndingDayReadBackStartsTheNewCycle() {
    CHECK(ComboMmSave_ReadBackCaughtInMoonCrash(kDawnOfANewDay));
}

// Entering MM with a save still at the crash's cutscene (a reset with Autosave on, or an item and a quit, before the
// fire wall): the new cycle, as the read-back would have started it.
void TestLoadLeftInTheCrashStartsTheNewCycle() {
    CHECK(ComboMmSave_LoadCaughtInMoonCrash(kMoonCrashDay, kAtMoonCrashCutscene));
}

// Day 4 anywhere else is the Fourth Day glitch, which a save keeps in vanilla too: it loads as it is.
void TestFourthDayGlitchIsKept() {
    CHECK(!ComboMmSave_LoadCaughtInMoonCrash(kMoonCrashDay, kElsewhere));
}

// Any other day loads as it is, at the crash's entrance or not.
void TestOtherDaysLoadAsTheyAre() {
    for (const int32_t day : { 0, 1, 2, 3 }) {
        for (const bool atMoonCrashCutscene : { kAtMoonCrashCutscene, kElsewhere }) {
            CHECK(!ComboMmSave_LoadCaughtInMoonCrash(day, atMoonCrashCutscene));
        }
    }
}

} // namespace

int main() {
    TestRandoSaveAlwaysSavesOnMoonCrash();
    TestVanillaSaveFollowsTheSetting();
    TestItemDuringTheCrashStartsTheNewCycle();
    TestNewCycleAndEarlierSavesAreReadBackAsTheyAre();
    TestEndingDayReadBackStartsTheNewCycle();
    TestLoadLeftInTheCrashStartsTheNewCycle();
    TestFourthDayGlitchIsKept();
    TestOtherDaysLoadAsTheyAre();

    if (ComboTest::gFailures != 0) {
        std::cerr << ComboTest::gFailures << " of " << ComboTest::gChecks << " checks FAILED\n";
        return 1;
    }
    std::cout << "comboMoonCrashSaveTest: all " << ComboTest::gChecks << " checks passed\n";
    return 0;
}
