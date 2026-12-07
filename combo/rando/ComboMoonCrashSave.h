// combo/rando/ComboMoonCrashSave.h
// ComboShip: what a Majora's Mask moon crash saves and reads back, and a save written while the moon crashed starts the
// new cycle the crash was starting. Header-only and C-compatible: compiled into 2ship.dll (MoonCrashSave.cpp;
// SaveManager.cpp's cycle-start copy; z_sram_NES.c: Sram_ResetSaveFromMoonCrash, and
// Combo_StartCycleIfLoadCaughtInMoonCrash for title_setup.c) and comboMoonCrashSaveTest. See docs/deviations/rando.md,
// "An MM save caught in the moon crash" and "A vanilla MM save's moon crash goes back to the cycle's start".
//
// The moon crash (Interface_StartMoonCrash, z_parameter.c) first writes the save the new cycle starts from (the
// end-of-cycle save on BeforeMoonCrash, MoonCrashSave.cpp, in every randomizer save or with Save on Moon Crash), then
// sets day 4, eventDayCount 4 and 6:00 + 10 for its own cutscene, and the fire wall reads that save back
// (CS_MISC_RESET_SAVE_FROM_MOON_CRASH, z_demo.c). Vanilla writes nothing in between. MM's save is also written whenever
// an item arrives (from Archipelago, from the other game, from a release) and by a reset with Autosave on, so such a
// write during the crash stores day 4: the read-back resumed on a fourth day, which has no dawn and no next moon crash.
#pragma once

#include <stdbool.h>
#include <stdint.h>

// The cycle's clock as a save holds it: Save.day, Save.eventDayCount and Save.time (z64save.h).
typedef struct ComboMmCycleClock {
    int32_t day;
    int32_t eventDayCount;
    uint16_t time;
} ComboMmCycleClock;

// CURRENT_DAY (z64save.h) is the save's day modulo this: the ending's "Dawn of a New Day" stores day 9 for day 4.
#define COMBO_MM_DAY_WRAP 5
// The day the moon crashes on (Interface_StartMoonCrash).
#define COMBO_MM_MOON_CRASH_DAY 4
// CLOCK_TIME(6, 0) (macros.h): dawn, a quarter of the 0x10000-unit day.
#define COMBO_MM_DAWN_TIME 0x4000
// A new cycle as Sram_SaveEndOfCycle leaves it: day 0 and no event days, just before the first dawn.
#define COMBO_MM_NEW_CYCLE_DAY 0
#define COMBO_MM_NEW_CYCLE_EVENT_DAYS 0
#define COMBO_MM_NEW_CYCLE_TIME (COMBO_MM_DAWN_TIME - 1)

// The moon crash writes the end-of-cycle save, as the Song of Time does: the cycle's progress is kept, and the crash
// sends Link to the dawn of the first day. Every randomizer save does, whatever its logic: Ship2Ship writes the live
// save whenever an item arrives, so the last save is no longer the cycle's start, and reading it back would resume
// wherever that write left the cycle (2S2H does it only in a glitchless seed). Any other save follows the Save on Moon
// Crash setting (gEnhancements.Cycle.SaveOnMoonCrash), as in 2S2H. randoSave: IS_RANDO.
static inline bool ComboMmSave_EndOfCycleOnMoonCrash(bool saveOnMoonCrashSetting, bool randoSave) {
    return randoSave || saveOnMoonCrashSetting;
}

// The cycle-start copy. Vanilla MM writes its save only at a cycle's start, so the crash's read-back (with Save on Moon
// Crash off) goes back to the start of the cycle, losing its progress. Ship2Ship also writes the live save (an item, a
// reset with Autosave on, continuing an owl statue save, a return through the portal), so a vanilla Majora's Mask or
// back-to-back save keeps a copy of the save as MM's own writes left it (SaveManager.cpp, comboCycleStartSave), and the
// crash reads that back. A randomizer save keeps none: its crash always writes the end-of-cycle save and reads back its
// last write, items that arrived during the crash included. randoSave: IS_RANDO.
static inline bool ComboMmSave_KeepsCycleStart(bool randoSave) {
    return !randoSave;
}

// The writers of MM's save.
typedef enum ComboMmSaveWrite {
    // A new file (SaveManager_WriteNewSave).
    COMBO_MM_WRITE_NEW_FILE,
    // MM's own write of its main save (the flash seam's new-cycle page): the Song of Time, the moon crash with Save on
    // Moon Crash on, the first arrival in Clock Town, the dawn after the ending.
    COMBO_MM_WRITE_MAIN_SAVE,
    // An owl save (the flash seam's owl page): an owl statue, Pause Menu Save, Autosave.
    COMBO_MM_WRITE_OWL_SAVE,
    // Ship2Ship's live write (SaveManager_SaveCurrentForCombo): an item, a reset with Autosave on, an owl statue save
    // continued, a return through the portal, co-op.
    COMBO_MM_WRITE_LIVE,
} ComboMmSaveWrite;

// The write stores the save as the cycle-start copy too.
static inline bool ComboMmSave_WriteUpdatesCycleStart(ComboMmSaveWrite write, bool randoSave) {
    if (!ComboMmSave_KeepsCycleStart(randoSave)) {
        return false;
    }
    return write == COMBO_MM_WRITE_NEW_FILE || write == COMBO_MM_WRITE_MAIN_SAVE;
}

// What the moon crash's read-back (and a load left in the crash) reads.
typedef enum ComboMmMoonCrashReadBack {
    // The save's last write, as before the copy existed.
    COMBO_MM_READ_BACK_LAST_SAVE,
    // The cycle-start copy.
    COMBO_MM_READ_BACK_CYCLE_START,
} ComboMmMoonCrashReadBack;

// hasCycleStartCopy: the save holds a copy (one from before the copy existed holds none, and reads back as before).
// The copy is the current cycle's only when it counts as many cycle resets (Save's threeDayResetCount, which
// Sram_SaveEndOfCycle raises) as the live save: a cycle start that did not update it (an older Ship2Ship's, or a write
// that dropped it) leaves an earlier cycle in it, and the last write is read back instead. With Save on Moon Crash on,
// the crash's own end-of-cycle save is the copy, so the setting keeps its effect.
static inline ComboMmMoonCrashReadBack ComboMmSave_MoonCrashReadBack(bool randoSave, bool hasCycleStartCopy,
                                                                     int32_t copyResetCount, int32_t liveResetCount) {
    if (!ComboMmSave_KeepsCycleStart(randoSave) || !hasCycleStartCopy || copyResetCount != liveResetCount) {
        return COMBO_MM_READ_BACK_LAST_SAVE;
    }
    return COMBO_MM_READ_BACK_CYCLE_START;
}

static inline bool ComboMmSave_OnMoonCrashDay(int32_t savedDay) {
    return (savedDay % COMBO_MM_DAY_WRAP) == COMBO_MM_MOON_CRASH_DAY;
}

// The crash's read-back found a save written during the crash. Vanilla writes nothing between the crash's start and
// its read-back, so it never finds one on the crash's day.
static inline bool ComboMmSave_ReadBackCaughtInMoonCrash(int32_t savedDay) {
    return ComboMmSave_OnMoonCrashDay(savedDay);
}

// A save loaded on entering MM was written during the crash and never read back: the session ended first (a reset
// with Autosave on, or an item and then a quit). Day 4 is also the Fourth Day glitch, which a save keeps in vanilla
// too, so only a save still at the crash cutscene's own entrance counts. atMoonCrashCutscene: the save's entrance is
// ENTRANCE(TERMINA_FIELD, 12).
static inline bool ComboMmSave_LoadCaughtInMoonCrash(int32_t savedDay, bool atMoonCrashCutscene) {
    return atMoonCrashCutscene && ComboMmSave_OnMoonCrashDay(savedDay);
}

// The clock a save caught in the crash resumes with: the new cycle's.
static inline ComboMmCycleClock ComboMmSave_NewCycleClock(void) {
    ComboMmCycleClock clock;
    clock.day = COMBO_MM_NEW_CYCLE_DAY;
    clock.eventDayCount = COMBO_MM_NEW_CYCLE_EVENT_DAYS;
    clock.time = COMBO_MM_NEW_CYCLE_TIME;
    return clock;
}
