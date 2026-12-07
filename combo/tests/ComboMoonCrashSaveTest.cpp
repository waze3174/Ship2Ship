// combo/tests/ComboMoonCrashSaveTest.cpp
//
// Tests for Majora's Mask's moon crash saves (combo/rando/ComboMoonCrashSave.h): every randomizer save writes the
// end-of-cycle save on a crash; a vanilla save's crash goes back to its cycle-start copy, which only cycle starts
// update; and a save written while the moon crashed (the crash's read-back, and a load on entering MM at the crash's
// own cutscene) starts the new cycle instead of a fourth day. Build and run:
// `cmake --build <dir> --target comboMoonCrashSaveTest`, then run the exe; it exits 0 when every check passes.
#include <cstdint>
#include <initializer_list>
#include <string>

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

// Only a cycle start (a new file, MM's own write of its save) stores the copy, and only in a vanilla save. An owl save
// and Ship2Ship's live write (an item, a reset with Autosave on, an owl save continued, a portal return) never do.
void TestOnlyCycleStartsUpdateTheCopy() {
    CHECK(ComboMmSave_WriteUpdatesCycleStart(COMBO_MM_WRITE_NEW_FILE, kVanillaSave));
    CHECK(ComboMmSave_WriteUpdatesCycleStart(COMBO_MM_WRITE_MAIN_SAVE, kVanillaSave));
    CHECK(!ComboMmSave_WriteUpdatesCycleStart(COMBO_MM_WRITE_OWL_SAVE, kVanillaSave));
    CHECK(!ComboMmSave_WriteUpdatesCycleStart(COMBO_MM_WRITE_LIVE, kVanillaSave));
    for (const ComboMmSaveWrite write :
         { COMBO_MM_WRITE_NEW_FILE, COMBO_MM_WRITE_MAIN_SAVE, COMBO_MM_WRITE_OWL_SAVE, COMBO_MM_WRITE_LIVE }) {
        CHECK(!ComboMmSave_WriteUpdatesCycleStart(write, kRandoSave));
    }
}

// The read-back takes the copy only when it is the current cycle's (as many resets as the live save).
void TestReadBackTakesOnlyACurrentCopy() {
    CHECK(ComboMmSave_MoonCrashReadBack(kVanillaSave, true, 3, 3) == COMBO_MM_READ_BACK_CYCLE_START);
    CHECK(ComboMmSave_MoonCrashReadBack(kVanillaSave, false, 0, 3) == COMBO_MM_READ_BACK_LAST_SAVE);
    // No copy reads as zero resets, the count of a first cycle: only the missing copy tells it apart.
    CHECK(ComboMmSave_MoonCrashReadBack(kVanillaSave, false, 0, 0) == COMBO_MM_READ_BACK_LAST_SAVE);
    CHECK(ComboMmSave_MoonCrashReadBack(kVanillaSave, true, 2, 3) == COMBO_MM_READ_BACK_LAST_SAVE);
    CHECK(ComboMmSave_MoonCrashReadBack(kVanillaSave, true, 4, 3) == COMBO_MM_READ_BACK_LAST_SAVE);
    CHECK(ComboMmSave_MoonCrashReadBack(kRandoSave, true, 3, 3) == COMBO_MM_READ_BACK_LAST_SAVE);
}

// One slot's MM section as the copy sees it, written the way SaveManager.cpp's writers write it: every write is the
// slot's last write, and the rule decides whether it is the copy too. A write is named by the moment it stores.
struct Slot {
    bool rando = false;
    int32_t liveResets = 0; // the live save's threeDayResetCount
    std::string lastWrite;
    bool hasCopy = false;
    int32_t copyResets = 0;
    std::string copy;

    void Write(ComboMmSaveWrite write, const std::string& moment) {
        if (write != COMBO_MM_WRITE_OWL_SAVE) { // an owl save is kept beside the save, not over it
            lastWrite = moment;
        }
        if (ComboMmSave_WriteUpdatesCycleStart(write, rando)) {
            hasCopy = true;
            copyResets = liveResets;
            copy = moment;
        }
    }
    // Sram_SaveEndOfCycle counts the reset, then MM writes its save: the Song of Time, and the moon crash with Save on
    // Moon Crash on (BeforeMoonCrash).
    void EndCycle(const std::string& moment) {
        ++liveResets;
        Write(COMBO_MM_WRITE_MAIN_SAVE, moment);
    }
    // An older Ship2Ship's Song of Time: the reset and the save, but no copy.
    void EndCycleWithoutCopy(const std::string& moment) {
        ++liveResets;
        lastWrite = moment;
    }
    // What the fire wall reads back: SaveManager.cpp's Combo_MMReadCycleStartSave, then the last write as before.
    std::string MoonCrashReadBack() const {
        return ComboMmSave_MoonCrashReadBack(rando, hasCopy, copyResets, liveResets) == COMBO_MM_READ_BACK_CYCLE_START
                   ? copy
                   : lastWrite;
    }
};

// Save on Moon Crash off: the crash goes back to the cycle's start, as in Majora's Mask, whatever Ship2Ship wrote
// since.
void TestVanillaCrashGoesBackToTheCycleStart() {
    Slot slot;
    slot.Write(COMBO_MM_WRITE_NEW_FILE, "new file");
    slot.Write(COMBO_MM_WRITE_MAIN_SAVE, "first arrival in Clock Town");
    slot.Write(COMBO_MM_WRITE_LIVE, "reset with Autosave on");
    CHECK(slot.MoonCrashReadBack() == "first arrival in Clock Town");

    slot.EndCycle("Song of Time");
    slot.Write(COMBO_MM_WRITE_OWL_SAVE, "owl statue");
    slot.Write(COMBO_MM_WRITE_LIVE, "owl statue save continued");
    slot.Write(COMBO_MM_WRITE_LIVE, "return through the portal");
    CHECK(slot.MoonCrashReadBack() == "Song of Time");
}

// Save on Moon Crash on: the crash's own end-of-cycle save is the cycle start it goes back to, with the cycle's
// progress.
void TestVanillaCrashWithTheSettingKeepsProgress() {
    Slot slot;
    slot.Write(COMBO_MM_WRITE_NEW_FILE, "new file");
    slot.EndCycle("Song of Time");
    slot.Write(COMBO_MM_WRITE_LIVE, "reset with Autosave on");
    slot.EndCycle("moon crash's end-of-cycle save");
    CHECK(slot.MoonCrashReadBack() == "moon crash's end-of-cycle save");
}

// A save from before the copy reads back its last write, as 0.3.4 did, until its next cycle start writes the copy: in
// its first cycle too (no reset counted yet, as a missing copy reads).
void TestOldSaveReadsBackAsBeforeUntilItsNextCycleStart() {
    Slot firstCycle;
    firstCycle.lastWrite = "0.3.4's last write";
    CHECK(firstCycle.MoonCrashReadBack() == "0.3.4's last write");

    Slot slot;
    slot.lastWrite = "0.3.4's last write";
    slot.liveResets = 2;
    CHECK(slot.MoonCrashReadBack() == "0.3.4's last write");

    slot.EndCycle("Song of Time");
    slot.Write(COMBO_MM_WRITE_LIVE, "reset with Autosave on");
    CHECK(slot.MoonCrashReadBack() == "Song of Time");
}

// A copy an older Ship2Ship left behind (its Song of Time counted a reset but kept no copy) is an earlier cycle's: the
// crash reads back the last write rather than going back a whole cycle.
void TestCopyLeftBehindIsNotReadBack() {
    Slot slot;
    slot.Write(COMBO_MM_WRITE_NEW_FILE, "new file");
    slot.EndCycle("Song of Time");
    slot.EndCycleWithoutCopy("older Ship2Ship's Song of Time");
    CHECK(slot.MoonCrashReadBack() == "older Ship2Ship's Song of Time");
}

// A randomizer save keeps no copy and reads back its last write, as 0.3.4 did (its crash always saves the end of the
// cycle first, and an item arriving during the crash stays).
void TestRandoSaveReadsBackItsLastWrite() {
    Slot slot;
    slot.rando = true;
    slot.Write(COMBO_MM_WRITE_NEW_FILE, "new file");
    slot.EndCycle("moon crash's end-of-cycle save");
    slot.Write(COMBO_MM_WRITE_LIVE, "item during the crash");
    CHECK(!slot.hasCopy);
    CHECK(slot.MoonCrashReadBack() == "item during the crash");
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
    TestOnlyCycleStartsUpdateTheCopy();
    TestReadBackTakesOnlyACurrentCopy();
    TestVanillaCrashGoesBackToTheCycleStart();
    TestVanillaCrashWithTheSettingKeepsProgress();
    TestOldSaveReadsBackAsBeforeUntilItsNextCycleStart();
    TestCopyLeftBehindIsNotReadBack();
    TestRandoSaveReadsBackItsLastWrite();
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
