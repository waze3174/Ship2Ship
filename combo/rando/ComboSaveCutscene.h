// combo/rando/ComboSaveCutscene.h
// ComboShip: a save written while one of a scene's own cutscenes played loads at its save point, with no cutscene.
// Header-only and C-compatible: compiled into soh.dll (Sram_OpenSave, z_sram.c) and comboSaveCutsceneTest. See
// docs/deviations/rando.md, "A save caught in a cutscene".
//
// From 0xFFF0 up, gSaveContext.cutsceneIndex makes Play_Init load one of the scene's cutscene layers (z_play.c).
// Vanilla's saves hold such an index only on a new file (the intro, Sram_InitSave), but OoT's save is also written
// whenever an item arrives from MM, from Archipelago or from a release, which can happen mid-cutscene (OoT's ending).
// Sram_OpenSave starts the load at the save point of the scene last saved in, where the caught index picks a cutscene
// layer that scene may not have: a black room that voids out and reloads with the same index.
#pragma once

#include <stdbool.h>
#include <stdint.h>

// The first cutsceneIndex that names one of the scene's own cutscenes (Play_Init).
#define COMBO_SAVE_FIRST_SCENE_CUTSCENE 0xFFF0
// A new file's intro (Sram_InitSave), which stays in the save until the file is first played.
#define COMBO_SAVE_NEW_FILE_INTRO 0xFFF1
// A triggered cutscene being started (z_demo.c). Play_Init clears it itself, so a save holding it loads as usual.
#define COMBO_SAVE_CUTSCENE_STARTING 0xFFFD
#define COMBO_SAVE_NO_CUTSCENE 0

// savedCutscene: the save's cutsceneIndex. atNewFileStart: the save's entrance is where a new file begins.
static inline bool ComboSave_CaughtInCutscene(int32_t savedCutscene, bool atNewFileStart) {
    if (savedCutscene < COMBO_SAVE_FIRST_SCENE_CUTSCENE || savedCutscene == COMBO_SAVE_CUTSCENE_STARTING) {
        return false;
    }
    return !(savedCutscene == COMBO_SAVE_NEW_FILE_INTRO && atNewFileStart);
}

// The cutsceneIndex a load starts with.
static inline int32_t ComboSave_CutsceneToLoad(int32_t savedCutscene, bool atNewFileStart) {
    return ComboSave_CaughtInCutscene(savedCutscene, atNewFileStart) ? COMBO_SAVE_NO_CUTSCENE : savedCutscene;
}
