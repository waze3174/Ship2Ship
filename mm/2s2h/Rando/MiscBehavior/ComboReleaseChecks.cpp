// mm/2s2h/Rando/MiscBehavior/ComboReleaseChecks.cpp — ComboShip: MM's side of "Release checks on boss kill".
// Combo-owned file (2ship GLOB_RECURSE). The launcher (Combo_ReleaseGameChecks) calls MM_ReleaseRemainingChecks once
// Majora is beaten; this marks every uncollected shuffled MM check collected and hands its item over with no get-item
// cutscene and no textbox. Deviation record: docs/deviations/rando.md "Release checks on boss kill".
#ifdef COMBO_BUILD

#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>
#include <libultraship/libultraship.h>

#include "ComboExport.h"
#include "ComboRelease.h"
#include "2s2h/BenGui/Notification.h"
#include "MiscBehavior.h"
#include "2s2h/Rando/StaticData/StaticData.h"
#include "2s2h/SaveManager/SaveManager.h"

extern "C" {
#include "variables.h"
}

// BenPort.cpp: the save-direct give of a resolved item (the one the cross-game delivery and Anchor use).
void Combo_MM_GiveDormantResolved(RandoItemId rid);
// BenPort.cpp: routes a foreign item to the other game's resident save; MMAnchor.cpp shares it with teammates.
extern "C" void (*gMMComboCrossDeliver)(int targetGame, const char* itemName, const char* srcCheckName);
extern "C" void MMAnchor_BroadcastCrossItem(int targetGame, const char* itemName, const char* srcCheckName);

namespace {

// A check still owed to the player. One the CheckQueue has flagged eligible is already on its way through the normal
// give, so it is left to that, rather than given twice.
bool IsRemaining(const RandoSaveCheck& check) {
    return check.shuffled && !check.obtained && !check.eligible;
}

bool IsRemainingCheck(RandoCheckId rc) {
    return IsRemaining(RANDO_SAVE_CHECKS[rc]);
}

// Another player's item (Archipelago) is also the foreign sentinel. A release of Ocarina of Time collects only this
// slot's own Ocarina of Time items from MM: the other players' items are not ours to send.
bool HoldsOtherPlayersItem(RandoCheckId rc) {
    const ComboRando::ForeignItem* foreign = Rando::MiscBehavior::MM_LookupForeign(rc);
    return foreign != nullptr && foreign->ap;
}

// A remaining check holding an Ocarina of Time item of this slot: what a release of Ocarina of Time collects from MM.
bool IsRemainingForeignCheck(RandoCheckId rc) {
    return IsRemaining(RANDO_SAVE_CHECKS[rc]) &&
           ComboRelease::CollectedWithTheReleasedGame(RANDO_SAVE_CHECKS[rc].randoItemId == RI_COMBO_FOREIGN,
                                                      HoldsOtherPlayersItem(rc));
}

void MarkCollected(RandoSaveCheck& check) {
    check.obtained = true;
    check.cycleObtained = true;
    check.eligible = false;
}

// What releasing the check gives (ComboRelease::WhatAReleaseGives); `foreign` is set for a check holding the other
// game's item or another player's, whose foreign-map entry says which.
ComboRelease::ReleaseGives WhatReleasing(RandoCheckId rc, RandoItemId placed, const ComboRando::ForeignItem*& foreign) {
    foreign = nullptr;
    if (placed == RI_COMBO_FOREIGN) {
        foreign = Rando::MiscBehavior::MM_LookupForeign(rc);
        if (foreign == nullptr) {
            SPDLOG_WARN("[ComboShip] release: MM foreign sentinel at '{}' has no foreign-map entry; dropping",
                        Rando::StaticData::GetCheckDisplayName(rc));
            return ComboRelease::ReleaseGives::kMarkOnly;
        }
    }
    return ComboRelease::WhatAReleaseGives(placed == RI_TRAP, placed == RI_COMBO_FOREIGN,
                                           foreign != nullptr && foreign->trap, foreign != nullptr && foreign->ap,
                                           foreign != nullptr && foreign->apTrap);
}

// A check holding an Ocarina of Time item: the item goes to OoT's save like any pickup's, and to teammates.
void ReleaseForeign(RandoCheckId rc, const ComboRando::ForeignItem& foreign) {
    const std::string& checkName = Rando::StaticData::GetCheckDisplayName(rc);
    if (gMMComboCrossDeliver != nullptr) {
        gMMComboCrossDeliver(static_cast<int>(foreign.itemGame), foreign.itemName.c_str(), checkName.c_str());
    }
    MMAnchor_BroadcastCrossItem(static_cast<int>(foreign.itemGame), foreign.itemName.c_str(), checkName.c_str());
}

// An MM item: resolved against the save as it stands now (so progressive items come out in order), given, shared.
void ReleaseNative(RandoCheckId rc, RandoItemId placed) {
    RandoItemId item = Rando::ConvertItem(placed, rc);
    if (item == RI_JUNK) {
        item = Rando::CurrentJunkItem(rc);
    }
    Combo_MM_GiveDormantResolved(item);
    Rando::MiscBehavior::BroadcastCheckObtainedIfFirst(rc, placed, false);
}

// The check is marked first, so nothing can queue it again, and whatever it holds, another player's item included. A
// trap is collected and never sprung.
void ReleaseCheck(RandoCheckId rc) {
    RandoSaveCheck& check = RANDO_SAVE_CHECKS[rc];
    const RandoItemId placed = check.randoItemId;
    MarkCollected(check);
    const ComboRando::ForeignItem* foreign = nullptr;
    switch (WhatReleasing(rc, placed, foreign)) {
        case ComboRelease::ReleaseGives::kSkip:
        case ComboRelease::ReleaseGives::kMarkOnly:
            return;
        case ComboRelease::ReleaseGives::kThisGame:
            ReleaseNative(rc, placed);
            return;
        case ComboRelease::ReleaseGives::kOtherGame:
            ReleaseForeign(rc, *foreign);
            return;
    }
}

// The checks `wanted` picks.
template <class Wanted> std::vector<RandoCheckId> PickChecks(Wanted wanted) {
    std::vector<RandoCheckId> picked;
    for (const auto& [rc, _] : Rando::StaticData::Checks) {
        if (wanted(rc)) {
            picked.push_back(rc);
        }
    }
    return picked;
}

// Releases `checks`, with one container write for the lot (ComboSaveBatch).
void ReleaseChecks(const std::vector<RandoCheckId>& checks) {
    ComboSaveBatch saveBatch;
    for (const RandoCheckId rc : checks) {
        ReleaseCheck(rc);
    }
    // The batch writes only a save something asked for, and a trap or an Ocarina of Time item asks for none.
    if (!checks.empty()) {
        SaveManager_SaveCurrentForCombo();
    }
}

// Releases every check `wanted` picks. Returns how many.
template <class Wanted> int ReleaseWhere(Wanted wanted) {
    const std::vector<RandoCheckId> released = PickChecks(wanted);
    ReleaseChecks(released);
    return static_cast<int>(released.size());
}

// Whether releasing the check hands the player an item: not a trap, and not another player's item (Archipelago).
bool GivesItem(RandoCheckId rc) {
    const ComboRando::ForeignItem* foreign = nullptr;
    return ComboRelease::ReleaseGivesAnItem(WhatReleasing(rc, RANDO_SAVE_CHECKS[rc].randoItemId, foreign));
}

// The checks a release takes: the remaining ones, but not another player's trap, which stays unchecked.
bool IsReleasable(RandoCheckId rc) {
    const ComboRando::ForeignItem* foreign = nullptr;
    return IsRemainingCheck(rc) &&
           WhatReleasing(rc, RANDO_SAVE_CHECKS[rc].randoItemId, foreign) != ComboRelease::ReleaseGives::kSkip;
}

} // namespace

// Releases every uncollected shuffled MM check to the player. Returns how many, or ComboRelease::kCannotRelease when no
// rando save is loaded. The tracker reads RANDO_SAVE_CHECKS live, so it shows them collected on its next frame.
extern "C" COMBO_EXPORT int MM_ReleaseRemainingChecks(void) try {
    if (!IS_RANDO || gSaveContext.fileNum == 0xFF) {
        return ComboRelease::kCannotRelease;
    }
    const int released = ReleaseWhere(IsReleasable);
    Notification::Emit({ .message = ComboRelease::ReleasedMessage(released), .suffix = ComboRelease::kMmName });
    SPDLOG_INFO("[ComboShip] MM_ReleaseRemainingChecks: released {} checks", released);
    return released;
} catch (const std::exception& e) {
    SPDLOG_ERROR("[ComboShip] MM_ReleaseRemainingChecks threw: {}", e.what());
    return ComboRelease::kCannotRelease;
} catch (...) {
    SPDLOG_ERROR("[ComboShip] MM_ReleaseRemainingChecks threw a non-std exception");
    return ComboRelease::kCannotRelease;
}

// The same release with no notification, for the launcher's "both bosses" release, which says it once for both games.
// MM may be the dormant game: like the collecting half below, it needs only the launcher's slot. Returns how many
// checks, or ComboRelease::kCannotRelease when MM holds no rando save for `fileNum`.
extern "C" COMBO_EXPORT int MM_ReleaseAllRemainingChecks(int fileNum) try {
    if (!IS_RANDO || gSaveContext.fileNum != fileNum) {
        return ComboRelease::kCannotRelease;
    }
    const int released = ReleaseWhere(IsReleasable);
    SPDLOG_INFO("[ComboShip] MM_ReleaseAllRemainingChecks: released {} checks", released);
    return released;
} catch (const std::exception& e) {
    SPDLOG_ERROR("[ComboShip] MM_ReleaseAllRemainingChecks threw: {}", e.what());
    return ComboRelease::kCannotRelease;
} catch (...) {
    SPDLOG_ERROR("[ComboShip] MM_ReleaseAllRemainingChecks threw a non-std exception");
    return ComboRelease::kCannotRelease;
}

// Catches an Archipelago file up with its server: each named check that is still owed (shuffled, not obtained) is
// marked obtained and, when it holds an item of this slot, the item given, as the release does for every check.
// `namesJson` is a JSON array of check names (Rando::StaticData::GetCheckDisplayName). A check that is already obtained
// or not shuffled is left alone, so naming one twice gives nothing twice. Returns how many checks it marked, with the
// number of items it gave in `itemsGiven`, or ComboRelease::kCannotRelease when MM holds no rando save for `fileNum`.
extern "C" COMBO_EXPORT int MM_ReleaseNamedChecks(const char* namesJson, int fileNum, int* itemsGiven) try {
    if (!IS_RANDO || gSaveContext.fileNum != fileNum || namesJson == nullptr) {
        return ComboRelease::kCannotRelease;
    }
    const std::set<std::string> named = nlohmann::json::parse(namesJson).get<std::set<std::string>>();
    const std::vector<RandoCheckId> toRelease = PickChecks([&named](RandoCheckId rc) {
        return IsRemainingCheck(rc) && named.count(Rando::StaticData::GetCheckDisplayName(rc)) != 0;
    });
    int given = 0;
    for (const RandoCheckId rc : toRelease) {
        given += GivesItem(rc) ? 1 : 0;
    }
    ReleaseChecks(toRelease);
    if (itemsGiven != nullptr) {
        *itemsGiven = given;
    }
    SPDLOG_INFO("[ComboShip] MM_ReleaseNamedChecks: marked {} of {} named checks, gave {} items", toRelease.size(),
                named.size(), given);
    return static_cast<int>(toRelease.size());
} catch (const std::exception& e) {
    SPDLOG_ERROR("[ComboShip] MM_ReleaseNamedChecks threw: {}", e.what());
    return ComboRelease::kCannotRelease;
} catch (...) {
    SPDLOG_ERROR("[ComboShip] MM_ReleaseNamedChecks threw a non-std exception");
    return ComboRelease::kCannotRelease;
}

// The collecting half of an Ocarina of Time release, as Archipelago collects a finished world's items from the other
// worlds: every uncollected MM check holding an Ocarina of Time item is marked obtained and its item sent to OOT (a
// trap to nobody), so MM's tracker counts it too. Silent. It runs on the played game's thread, usually OOT's with MM
// dormant; the resident save is written as a dormant cross-grant's is. `fileNum` is the launcher's slot. Returns how
// many checks, or ComboRelease::kCannotRelease when MM holds no rando save for that slot.
extern "C" COMBO_EXPORT int MM_ReleaseForeignChecks(int fileNum) try {
    if (!IS_RANDO || gSaveContext.fileNum != fileNum) {
        return ComboRelease::kCannotRelease;
    }
    const int collected = ReleaseWhere(IsRemainingForeignCheck);
    SPDLOG_INFO("[ComboShip] MM_ReleaseForeignChecks: collected {} MM checks holding Ocarina of Time items", collected);
    return collected;
} catch (const std::exception& e) {
    SPDLOG_ERROR("[ComboShip] MM_ReleaseForeignChecks threw: {}", e.what());
    return ComboRelease::kCannotRelease;
} catch (...) {
    SPDLOG_ERROR("[ComboShip] MM_ReleaseForeignChecks threw a non-std exception");
    return ComboRelease::kCannotRelease;
}

#endif // COMBO_BUILD
