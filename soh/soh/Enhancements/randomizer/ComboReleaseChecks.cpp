// soh/soh/Enhancements/randomizer/ComboReleaseChecks.cpp — ComboShip: OOT's side of "Release checks on boss kill".
// Combo-owned file (soh GLOB_RECURSE). The launcher (Combo_ReleaseGameChecks) calls SOH_ReleaseRemainingChecks once
// Ganon is beaten; this marks every uncollected shuffled OOT check collected and hands its item over with no get-item
// cutscene and no textbox. Deviation record: docs/deviations/rando.md "Release checks on boss kill".
#ifdef COMBO_BUILD

#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <libultraship/libultraship.h>

#include "ComboExport.h"
#include "ComboRelease.h"
#include "soh/OTRGlobals.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/Enhancements/randomizer/hook_handlers.h"
#include "soh/Enhancements/randomizer/randomizer.h"
#include "soh/Enhancements/randomizer/randomizer_check_tracker.h"
#include "soh/Enhancements/randomizer/static_data.h"
#include "soh/Network/Anchor/Anchor.h"
#include "soh/Notification/Notification.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "variables.h"
#include "functions.h"
extern PlayState* gPlayState;
}

// OTRGlobals.cpp: the save-direct give of a resolved OOT item (what a cross-game grant and Anchor use) and the save it
// owes; inside SOH_ComboSaveBatchBegin/End the save is made once, when the batch closes.
void Combo_GiveResolvedOOT(const GetItemEntry& gie);
void Combo_PersistOOT();
extern "C" void SOH_ComboSaveBatchBegin(void);
extern "C" void SOH_ComboSaveBatchEnd(void);
// OTRGlobals.cpp: routes a foreign item to the other game's resident save; Anchor.cpp shares it with teammates.
extern "C" void (*gComboCrossDeliver)(int targetGame, const char* itemName, const char* srcCheckName);
extern "C" void Anchor_BroadcastCrossItem(int targetGame, const char* itemName, const char* srcCheckName);
// Shared Items: a poke that has the launcher reconcile the two games' tiers on its next tick.
extern "C" void (*gComboSharedChanged)(int game, int fileNum);

namespace {

constexpr int kOotGameId = 0; // the GameId convention: 0 = OOT, 1 = MM
// Collectible flags below this are saved with the scene; the rest (tempCollect) last one visit, as in the game's own
// Flags_SetCollectible.
constexpr uint16_t kSavedCollectFlagCount = 0x20;
constexpr int kGsFlagSceneShift = 2; // four scenes' Skulltula flags share a byte (GET_GS_FLAGS)

struct SaveBatch {
    SaveBatch() {
        SOH_ComboSaveBatchBegin();
    }
    ~SaveBatch() {
        SOH_ComboSaveBatchEnd();
    }
    SaveBatch(const SaveBatch&) = delete;
    SaveBatch& operator=(const SaveBatch&) = delete;
};

// A check still owed to the player: shuffled and shown by the tracker, with an item placed, not yet collected. The one
// the item queue is giving this very frame is left to it, rather than given twice.
bool IsRemaining(RandomizerCheck rc) {
    if (rc == RC_UNKNOWN_CHECK || rc == RC_MAX || !CheckTracker::IsCheckShuffled(rc)) {
        return false;
    }
    Rando::ItemLocation* location = Rando::Context::GetInstance()->GetItemLocation(rc);
    return !location->IsExcluded() && location->GetPlacedRandomizerGet() != RG_NONE && !location->HasObtained() &&
           rc != OOT_GetQueuedDrawCheck();
}

bool IsCurrentScene(uint8_t scene) {
    return gPlayState != nullptr && gPlayState->sceneNum == scene;
}

// The scene flags are saved per scene, and the scene being played keeps its live copy in the play state, which the game
// writes back on leaving: so the live flag is set too, through the game's own setter.
void SpendChest(uint8_t scene, uint16_t flag) {
    gSaveContext.sceneFlags[scene].chest |= 1u << flag;
    if (IsCurrentScene(scene)) {
        Flags_SetTreasure(gPlayState, flag);
    }
}

void SpendCollectible(uint8_t scene, uint16_t flag) {
    if (flag == 0) {
        return; // the game ignores collectible flag 0
    }
    if (flag < kSavedCollectFlagCount) {
        gSaveContext.sceneFlags[scene].collect |= 1u << flag;
    }
    if (IsCurrentScene(scene)) {
        Flags_SetCollectible(gPlayState, flag);
    }
}

bool SpendRandomizerInf(RandomizerCheck rc) {
    const RandomizerInf inf = OTRGlobals::Instance->gRandomizer->GetRandomizerInfFromCheck(rc);
    if (inf == RAND_INF_MAX) {
        return false;
    }
    Flags_SetRandomizerInf(inf);
    return true;
}

// Sets the world flag the check's own pickup tests (the one the check tracker reads back in ComboCheckFlagObtained), so
// a chest, collectible, Skulltula, NPC gift, scrub, cow or shop slot in the world counts as spent and gives nothing
// again. Returns false for a check whose flag kind is not handled.
bool SpendWorldPickup(RandomizerCheck rc) {
    const Rando::SpoilerCollectionCheck check = Rando::StaticData::GetLocation(rc)->GetCollectionCheck();
    switch (check.type) {
        case SPOILER_CHK_CHEST:
            if (check.scene >= ARRAY_COUNT(gSaveContext.sceneFlags)) {
                return false;
            }
            SpendChest(check.scene, check.flag);
            return true;
        case SPOILER_CHK_COLLECTABLE:
            if (check.scene >= ARRAY_COUNT(gSaveContext.sceneFlags)) {
                return false;
            }
            SpendCollectible(check.scene, check.flag);
            return true;
        case SPOILER_CHK_GOLD_SKULLTULA:
            if ((check.scene >> kGsFlagSceneShift) >= ARRAY_COUNT(gSaveContext.gsFlags)) {
                return false;
            }
            SET_GS_FLAGS(check.scene, check.flag);
            return true;
        case SPOILER_CHK_EVENT_CHK_INF:
            Flags_SetEventChkInf(check.flag);
            return true;
        case SPOILER_CHK_ITEM_GET_INF:
            Flags_SetItemGetInf(check.flag);
            return true;
        case SPOILER_CHK_INF_TABLE:
            Flags_SetInfTable(check.flag);
            return true;
        case SPOILER_CHK_RANDOMIZER_INF:
            return SpendRandomizerInf(rc);
        default:
            return false;
    }
}

// What releasing the check gives (ComboRelease::WhatAReleaseGives); `foreign` is set for a check holding the other
// game's item or another player's, whose foreign-map entry says which.
ComboRelease::ReleaseGives WhatReleasing(RandomizerCheck rc, RandomizerGet placed,
                                         const ComboRando::ForeignItem*& foreign) {
    foreign = nullptr;
    if (placed == RG_COMBO_FOREIGN) {
        const std::string& checkName = Rando::StaticData::GetLocation(rc)->GetName();
        foreign = OOT_LookupForeign(gSaveContext.fileNum, checkName);
        if (foreign == nullptr) {
            SPDLOG_WARN("[ComboShip] release: OOT foreign sentinel at '{}' has no foreign-map entry; dropping",
                        checkName);
            return ComboRelease::ReleaseGives::kMarkOnly;
        }
    }
    return ComboRelease::WhatAReleaseGives(placed == RG_ICE_TRAP, placed == RG_COMBO_FOREIGN,
                                           foreign != nullptr && foreign->trap, foreign != nullptr && foreign->ap,
                                           foreign != nullptr && foreign->apTrap);
}

// A check holding a Majora's Mask item: the item goes to MM's save like any pickup's, and to teammates.
void ReleaseForeign(RandomizerCheck rc, const ComboRando::ForeignItem& foreign) {
    const std::string& checkName = Rando::StaticData::GetLocation(rc)->GetName();
    if (gComboCrossDeliver != nullptr) {
        gComboCrossDeliver(static_cast<int>(foreign.itemGame), foreign.itemName.c_str(), checkName.c_str());
    }
    Anchor_BroadcastCrossItem(static_cast<int>(foreign.itemGame), foreign.itemName.c_str(), checkName.c_str());
}

// An OOT item: resolved against the save as it stands now (so progressive items come out in order), given, shared.
void ReleaseNative(RandomizerCheck rc) {
    const GetItemEntry entry = Rando::Context::GetInstance()->GetFinalGIEntry(rc, true, GI_NONE, false);
    Combo_GiveResolvedOOT(entry);
    if (Anchor::Instance != nullptr) {
        Anchor::Instance->SendPacket_GiveItem(entry.tableId, entry.getItemId);
    }
}

void GiveCheckItem(RandomizerCheck rc, RandomizerGet placed) {
    const ComboRando::ForeignItem* foreign = nullptr;
    switch (WhatReleasing(rc, placed, foreign)) {
        case ComboRelease::ReleaseGives::kSkip:
        case ComboRelease::ReleaseGives::kMarkOnly:
            return;
        case ComboRelease::ReleaseGives::kThisGame:
            ReleaseNative(rc);
            return;
        case ComboRelease::ReleaseGives::kOtherGame:
            ReleaseForeign(rc, *foreign);
            return;
    }
}

// Collected the way the tracker marks a pickup (CheckTracker::SetCheckCollected): a row the player had skipped is no
// longer skipped, or it would keep its un-skip button.
void MarkCollected(Rando::ItemLocation* location) {
    location->SetCheckStatus(RCSHOW_COLLECTED);
    if (location->GetIsSkipped()) {
        location->SetIsSkipped(false);
    }
}

// The check is marked first, so nothing can queue it again, and its world pickup is spent whatever it held. A trap is
// collected and never sprung. Returns whether the world pickup could be spent.
bool ReleaseCheck(RandomizerCheck rc) {
    Rando::ItemLocation* location = Rando::Context::GetInstance()->GetItemLocation(rc);
    const RandomizerGet placed = location->GetPlacedRandomizerGet();
    MarkCollected(location);
    const bool worldPickupSpent = SpendWorldPickup(rc);
    GiveCheckItem(rc, placed);
    return worldPickupSpent;
}

// Another player's item (Archipelago) is also the foreign sentinel. A release of Majora's Mask collects only this
// slot's own Majora's Mask items from OOT: the other players' items are not ours to send.
bool HoldsOtherPlayersItem(RandomizerCheck rc) {
    const ComboRando::ForeignItem* foreign =
        OOT_LookupForeign(gSaveContext.fileNum, Rando::StaticData::GetLocation(rc)->GetName());
    return foreign != nullptr && foreign->ap;
}

// A remaining check holding a Majora's Mask item: what a release of Majora's Mask collects from OOT.
bool IsRemainingForeign(RandomizerCheck rc) {
    return IsRemaining(rc) &&
           ComboRelease::CollectedWithTheReleasedGame(
               Rando::Context::GetInstance()->GetItemLocation(rc)->GetPlacedRandomizerGet() == RG_COMBO_FOREIGN,
               HoldsOtherPlayersItem(rc));
}

// The checks `wanted` picks.
template <class Wanted> std::vector<RandomizerCheck> PickChecks(Wanted wanted) {
    std::vector<RandomizerCheck> picked;
    for (const Rando::Location& location : Rando::StaticData::GetLocationTable()) {
        if (wanted(location.GetRandomizerCheck())) {
            picked.push_back(location.GetRandomizerCheck());
        }
    }
    return picked;
}

void ReleaseChecks(const std::vector<RandomizerCheck>& checks) {
    for (const RandomizerCheck rc : checks) {
        if (!ReleaseCheck(rc)) {
            SPDLOG_WARN("[ComboShip] release: '{}' has no world flag to spend; its pickup may give again",
                        Rando::StaticData::GetLocation(rc)->GetName());
        }
    }
}

// Releases every check `wanted` picks and returns them.
template <class Wanted> std::vector<RandomizerCheck> ReleaseWhere(Wanted wanted) {
    const std::vector<RandomizerCheck> released = PickChecks(wanted);
    ReleaseChecks(released);
    return released;
}

// Whether releasing the check hands the player an item: not a trap, and not another player's item (Archipelago).
bool GivesItem(RandomizerCheck rc) {
    const ComboRando::ForeignItem* foreign = nullptr;
    return ComboRelease::ReleaseGivesAnItem(
        WhatReleasing(rc, Rando::Context::GetInstance()->GetItemLocation(rc)->GetPlacedRandomizerGet(), foreign));
}

// The checks a release takes: the remaining ones, but not another player's trap, which stays unchecked.
bool IsReleasable(RandomizerCheck rc) {
    const ComboRando::ForeignItem* foreign = nullptr;
    return IsRemaining(rc) &&
           WhatReleasing(rc, Rando::Context::GetInstance()->GetItemLocation(rc)->GetPlacedRandomizerGet(), foreign) !=
               ComboRelease::ReleaseGives::kSkip;
}

// A row the tracker shows and counts without it being a check to release, such as a shop's unshuffled slots under
// shopsanity, is marked collected as well, so the released game's totals come out full. It has no item and no flag.
int MarkShownRowsCollected() {
    int marked = 0;
    for (const Rando::Location& location : Rando::StaticData::GetLocationTable()) {
        const RandomizerCheck rc = location.GetRandomizerCheck();
        if (rc == RC_UNKNOWN_CHECK || rc == RC_MAX || rc == OOT_GetQueuedDrawCheck() ||
            !CheckTracker::IsVisibleInCheckTracker(rc)) {
            continue;
        }
        Rando::ItemLocation* itemLocation = Rando::Context::GetInstance()->GetItemLocation(rc);
        if (itemLocation->HasObtained()) {
            continue;
        }
        MarkCollected(itemLocation);
        ++marked;
    }
    return marked;
}

// Releases every remaining shuffled check and marks the tracker rows the release counts. Returns how many checks.
int ReleaseAllRemaining() {
    std::vector<RandomizerCheck> released;
    int shownRows = 0;
    {
        SaveBatch saveBatch;
        released = ReleaseWhere(IsReleasable);
        shownRows = MarkShownRowsCollected();
        CheckTracker::SpoilAreasFromChecks(released);
        CheckTracker::RecalculateAllAreaTotals();
        CheckTracker::RecalculateAvailableChecks();
        Combo_PersistOOT();
    }
    if (gComboSharedChanged != nullptr) {
        gComboSharedChanged(kOotGameId, gSaveContext.fileNum);
    }
    SPDLOG_INFO("[ComboShip] OOT release: released {} checks, marked {} more tracker rows collected", released.size(),
                shownRows);
    return static_cast<int>(released.size());
}

} // namespace

// The release setting's value (ComboRelease::Mode): 0 off, 1 per game, 2 both bosses.
extern "C" COMBO_EXPORT int SOH_ComboReleaseOnBossKillMode(void) {
    return static_cast<int>(ComboRelease::ModeOf(CVarGetInteger(ComboRelease::kSettingCVar, 0)));
}

// Releases every uncollected shuffled OOT check to the player. Returns how many, or ComboRelease::kCannotRelease when
// no rando save is loaded. One save for the lot (SaveBatch); the tracker marks them collected.
extern "C" COMBO_EXPORT int SOH_ReleaseRemainingChecks(void) try {
    if (!IS_RANDO || !GameInteractor::IsSaveLoaded()) {
        return ComboRelease::kCannotRelease;
    }
    const int count = ReleaseAllRemaining();
    Notification::Emit({ .message = ComboRelease::ReleasedMessage(count), .suffix = ComboRelease::kOotName });
    return count;
} catch (const std::exception& e) {
    SPDLOG_ERROR("[ComboShip] SOH_ReleaseRemainingChecks threw: {}", e.what());
    return ComboRelease::kCannotRelease;
} catch (...) {
    SPDLOG_ERROR("[ComboShip] SOH_ReleaseRemainingChecks threw a non-std exception");
    return ComboRelease::kCannotRelease;
}

// The same release with no notification, for the launcher's "both bosses" release, which says it once for both games.
// OOT may be the dormant game (no play state): like the collecting half below, it needs only the launcher's slot.
// Returns how many checks, or ComboRelease::kCannotRelease when OOT holds no rando save for `fileNum`.
extern "C" COMBO_EXPORT int SOH_ReleaseAllRemainingChecks(int fileNum) try {
    if (!IS_RANDO || gSaveContext.fileNum != fileNum) {
        return ComboRelease::kCannotRelease;
    }
    return ReleaseAllRemaining();
} catch (const std::exception& e) {
    SPDLOG_ERROR("[ComboShip] SOH_ReleaseAllRemainingChecks threw: {}", e.what());
    return ComboRelease::kCannotRelease;
} catch (...) {
    SPDLOG_ERROR("[ComboShip] SOH_ReleaseAllRemainingChecks threw a non-std exception");
    return ComboRelease::kCannotRelease;
}

// Catches an Archipelago file up with its server: each named check that is still owed (shuffled, not obtained) is
// marked collected, its world pickup spent and, when it holds an item of this slot, the item given, as the release does
// for every check. `namesJson` is a JSON array of check names. A check that is already obtained or not shuffled is left
// alone, so naming one twice gives nothing twice. Returns how many checks it marked, with the number of items it gave
// in `itemsGiven`, or ComboRelease::kCannotRelease when OOT holds no rando save for `fileNum`.
extern "C" COMBO_EXPORT int SOH_ReleaseNamedChecks(const char* namesJson, int fileNum, int* itemsGiven) try {
    if (!IS_RANDO || gSaveContext.fileNum != fileNum || namesJson == nullptr) {
        return ComboRelease::kCannotRelease;
    }
    const nlohmann::json parsed = nlohmann::json::parse(namesJson);
    const std::set<std::string> named = parsed.get<std::set<std::string>>();
    const std::vector<RandomizerCheck> owed = PickChecks([&named](RandomizerCheck rc) {
        return IsRemaining(rc) && named.count(Rando::StaticData::GetLocation(rc)->GetName()) != 0;
    });
    int given = 0;
    for (const RandomizerCheck rc : owed) {
        given += GivesItem(rc) ? 1 : 0;
    }
    if (!owed.empty()) {
        SaveBatch saveBatch;
        ReleaseChecks(owed);
        CheckTracker::SpoilAreasFromChecks(owed);
        CheckTracker::RecalculateAllAreaTotals();
        CheckTracker::RecalculateAvailableChecks();
        Combo_PersistOOT();
    }
    if (itemsGiven != nullptr) {
        *itemsGiven = given;
    }
    SPDLOG_INFO("[ComboShip] SOH_ReleaseNamedChecks: marked {} of {} named checks, gave {} items", owed.size(),
                named.size(), given);
    return static_cast<int>(owed.size());
} catch (const std::exception& e) {
    SPDLOG_ERROR("[ComboShip] SOH_ReleaseNamedChecks threw: {}", e.what());
    return ComboRelease::kCannotRelease;
} catch (...) {
    SPDLOG_ERROR("[ComboShip] SOH_ReleaseNamedChecks threw a non-std exception");
    return ComboRelease::kCannotRelease;
}

// The collecting half of a Majora's Mask release, as Archipelago collects a finished world's items from the other
// worlds: every uncollected OOT check holding a Majora's Mask item is marked collected, its world pickup spent and its
// item sent to MM (a trap to nobody), so OOT's tracker counts it too. Silent. It runs on the played game's thread,
// usually MM's with OOT dormant: with no play state only the saved flags are set, and the save is written as a dormant
// cross-grant's is. `fileNum` is the launcher's slot. Returns how many checks, or ComboRelease::kCannotRelease when OOT
// holds no rando save for that slot.
extern "C" COMBO_EXPORT int SOH_ReleaseForeignChecks(int fileNum) try {
    if (!IS_RANDO || gSaveContext.fileNum != fileNum) {
        return ComboRelease::kCannotRelease;
    }
    std::vector<RandomizerCheck> collected;
    {
        SaveBatch saveBatch;
        collected = ReleaseWhere(IsRemainingForeign);
        if (!collected.empty()) {
            CheckTracker::RecalculateAllAreaTotals();
            CheckTracker::RecalculateAvailableChecks();
            Combo_PersistOOT();
        }
    }
    const int count = static_cast<int>(collected.size());
    SPDLOG_INFO("[ComboShip] SOH_ReleaseForeignChecks: collected {} OOT checks holding Majora's Mask items", count);
    return count;
} catch (const std::exception& e) {
    SPDLOG_ERROR("[ComboShip] SOH_ReleaseForeignChecks threw: {}", e.what());
    return ComboRelease::kCannotRelease;
} catch (...) {
    SPDLOG_ERROR("[ComboShip] SOH_ReleaseForeignChecks threw a non-std exception");
    return ComboRelease::kCannotRelease;
}

#endif // COMBO_BUILD
