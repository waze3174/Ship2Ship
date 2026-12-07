# ComboShip deviations — Randomizer & cross-world fill

Preserved deviations — keep across upstream merges. See [../UPSTREAM_MERGES.md](../UPSTREAM_MERGES.md) for the merge mechanism.

## Cross-World Randomizer (ComboShip feature) — Increment 1 (2026-06-04)

A net-new ComboShip feature (cross-game item delivery), not an upstream adaptation — but it adds
`#ifdef COMBO_BUILD`-guarded blocks to vendored **soh** and **mm** port files. Every block is guarded
and carries a `// ComboShip:` comment; **preserve these on future upstream merges** (they will not
conflict unless upstream rewrites the exact functions). Spec/plan:
`docs/superpowers/specs/2026-06-04-combo-crossworld-randomizer-scope-a.md` /
`docs/superpowers/plans/2026-06-04-crossworld-randomizer-increment-1-mailbox.md`.

The delivery channel is a header-only mailbox `combo/rando/CrossMailbox.h` (`namespace ComboRando`,
not an upstream file) backed by `saves/combo/slot{N}.mailbox.json`, keyed by the canonical 0-based
slot N. **Both engines hold N in `gSaveContext.fileNum` at runtime** — OOT directly, and MM because
`SaveManager_LoadSaveFile` stores `mmFileNum - 1` (the `+1` MM-file offset is on-disk only). So all
four mailbox sites use `gSaveContext.fileNum` as-is; do NOT subtract 1 on the MM side (that was an
early bug — it made OOT(N) and MM(N-1) miss each other and killed slot 0 via a `slot<0` guard).
Increment 1 proves the channel with debug send-triggers + a
placeholder blue-rupee grant on receive; real seed generation, pickup-interception, foreign-item
markers and the gift presentation are later increments.

**New, non-upstream files (no merge risk):**
- `combo/rando/CrossMailbox.h` — the shared mailbox module (compiled into soh.dll, 2ship.dll, Ship2Ship.exe).

**Build glue (preserve on merges):**
- `combo/CMakeLists.txt` — `find_package(nlohmann_json)` + link to `Ship2Ship`; `target_include_directories(Ship2Ship PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})`.
- `soh/CMakeLists.txt` and `mm/CMakeLists.txt` — added `${CMAKE_CURRENT_SOURCE_DIR}/../combo` to each game target's include dirs so `"rando/CrossMailbox.h"` resolves.

**soh (`soh/soh/...`, all COMBO_BUILD-guarded):**
- `combo/ComboShip.cpp` — startup log of any leftover mailbox (slot 0) — diagnostic only.
- `Enhancements/randomizer/hook_handlers.cpp` — `RandomizerOnPlayerUpdateForCrossMailboxHandler` (drains OOT-bound mailbox entries on `OnPlayerUpdate`, placeholder blue-rupee grant; `0xFF` no-save guard) + its hook register/unregister/reset lifecycle (mirrors `onPlayerUpdateForItemQueueHook`). **Registered BEFORE the `if (!IS_RANDO) return;` gate** so it runs in any combo save, not just rando ones (the channel is a combo-level feature; no-op on empty mailbox). Guarded `#include "rando/CrossMailbox.h"`.
- `Enhancements/debugconsole.cpp` — `cross_send <itemName>` console command (enqueues an MM-bound entry for the current slot).

**mm (`mm/2s2h/...`, all COMBO_BUILD-guarded):**
- `Rando/MiscBehavior/CheckQueue.cpp` — `Rando_CrossMailboxDrain` (drains MM-bound entries each player-update, placeholder grant; guards the `0xFF` no-save sentinel and uses `gSaveContext.fileNum` directly as the slot) and `InitCrossMailboxDrain` (registers it via `COND_ID_HOOK(OnActorUpdate, ACTOR_PLAYER, true, …)` — **NOT rando-gated**: combo MM saves aren't `SAVETYPE_RANDO` until the Increment 2 generator, and the channel must deliver regardless; no-op on empty mailbox).
- `Rando/MiscBehavior/MiscBehavior.h` / `MiscBehavior.cpp` — declaration of `InitCrossMailboxDrain` + its call from `OnFileLoad` (alongside the CheckQueue hook).
- `DeveloperTools/SaveEditor.cpp` — debug button in `DrawRandoTab()` enqueuing an OOT-bound entry.

**Note:** the receive drains read the mailbox file every player-update frame — an accepted Increment-1
simplification (tiny file, correctness-first); a later increment can throttle or drain on
game-gain-control instead.

## Cross-World Randomizer — Increment 2, Task 3: OOT placement injection at save creation (2026-06-04)

Net-new ComboShip feature (OOT side of the combo rando injection pipeline). Only one vendored
game-source file is touched, and only via an additive `#ifdef COMBO_BUILD` guard.

**Game-source deviation (additive, guarded — preserve on future soh merges):**

- `soh/src/code/z_sram.c` (`Sram_InitSave`, ~line 266): new `#ifdef COMBO_BUILD` block fires
  `gComboGenerateCallback(fileNum)` immediately before `u8 currentQuest = ...` is read, then
  forces `questType[buttonIndex] = QUEST_RANDOMIZER`. **Why:** the combo generator must run
  (via `SOH_ApplyRandoPlacements`) and `SetSeedGenerated(true)` must be called **before**
  `Randomizer_IsSeedGenerated()` is tested two lines later; if the callback hasn't run yet,
  the `currentQuest == QUEST_RANDOMIZER && IsSeedGenerated()` branch is never taken and
  `Randomizer_InitSaveFile()` is never called. The force-to-RANDOMIZER is intentional: in a
  ComboShip session every save is a rando save (the combo generator owns placement).

**New non-upstream files (no merge risk):**
- `combo/rando/CrossWorldRando.h` — header-only combo spoiler generator (permutation phase 1).

**soh.dll exports added (`soh/soh/OTRGlobals.cpp`, all `extern "C" __declspec(dllexport)`):**
- `SOH_DumpRandoStaticData` — now runs the headless prep sequence
  (`GetLogic()->Reset()`, `FinalizeSettings({},{})`, `GenerateLocationPool()`) to dump only
  `ctx->allLocations` (the real shuffled-check set) instead of all RC_MAX entries. Required
  `#include "soh/Enhancements/randomizer/logic.h"` in `OTRGlobals.cpp` (Logic was forward-declared
  in SeedContext.h; `->Reset()` needs the full type).
- `SOH_ApplyRandoPlacements(const char* json)` — applies the combo generator's `{"check":"item",...}`
  map: `locationNameToEnum[name]` → rc, `itemNameToEnum[item]` → rg, `PlaceItemInLocation(rc,rg,false,false)`,
  then `SetSeedGenerated(true)`. Calls `ItemReset()` first so all locations start from RG_NONE.
- `SOH_SetOnComboGenerateCallback(void(*)(int))` — registers `gComboGenerateCallback`, the
  fn-pointer fired by the z_sram.c hook. Pattern mirrors `gComboSaveInitCallback`.

## Cross-World Randomizer — Increment 2, Task 4: MM rando save injection at save creation (2026-06-04)

MM side of the combo rando injection pipeline. No vendored MM game-source touched — the new export
lives in port code (`BenPort.cpp`), and placement is fed through MM's *existing*
`Rando::Spoiler::ApplyToSaveContext` path. The combo layer owns placement; MM's own generator
(`GeneratePools`/logic) is never run.

**2ship.dll export added (`mm/2s2h/BenPort.cpp`, `extern "C" __declspec(dllexport)`):**
- `MM_InitRandoSaveFile(int fileNum, const char* placementJson, const unsigned char* ootName8)` — creates a RANDO MM save for the
  given OOT slot from the combined spoiler's `"mm"` slice (`{ "<RC_name>": "<itemSpoilerName>", ... }`):
  1. `SaveManager_InitNewSaveForSlot(fileNum + 1)` — playable combo baseline (Human Link, South Clock
     Town, ocarina/songs), then restore `gSaveContext.fileNum = fileNum` (Sram_InitNewSave reset it) so
     `SaveManager_SaveCurrentForCombo` re-writes the right slot.
  2. `saveType = SAVETYPE_RANDO`, zero the rando struct + seed `foundDungeonKeys` (mirrors `OnFileCreate`).
  3. Build a minimal MM spoiler (`finalSeed:0`, empty `options`/`startingItems`, `checks` = the placement
     slice) and call `Rando::Spoiler::ApplyToSaveContext` — which writes `randoSaveChecks`. **Never** calls
     `GrantStartingItems`/`Item_Give` (headless; those need `gPlayState`). Marks the two always-eligible
     starting checks (Deku Mask / Song of Healing) like `OnFileCreate` does. Falls back to a vanilla save
     on any exception.
  4. `SaveManager_SaveCurrentForCombo()` persists the rando save to `saves/2ship/file{N+1}.json`.

**combo (`combo/ComboShip.cpp`):**
- `Combo_OnGenerate` now stashes the spoiler's `"mm"` slice into `g_PendingMMPlacements` (cleared first
  so a generator failure can't reuse a stale slice).
- `Combo_OnOOTSaveInit` calls `MM_InitRandoSaveFile(fileNum, g_PendingMMPlacements)` when a placement is
  stashed (the generate callback fires earlier in the same new-save flow), else falls back to the vanilla
  `MM_InitSaveFile`. Resolves the new `MM_InitRandoSaveFile` symbol from `2ship.dll`. Both init exports
  also take the OOT-entered file name (`SOH_GetCurrentPlayerName`, same font codes in both games) so the
  MM save is created with the player's name instead of the LINK default.

## Cross-World Randomizer — Increment 6: foreign markers + send interception + real grants (2026-06-04)

Wires cross-placed (foreign) items to the delivery channel: a check whose item belongs to the OTHER
game holds a per-game **sentinel** item; at pickup the game diverts the real item through the mailbox
instead of granting locally, and the receiving game grants the real item. Replaces the Increment 1
placeholder blue-rupee grants on both receive drains. All vendored-source edits are additive and
either `#ifdef COMBO_BUILD`-guarded or appended enum/table entries — **preserve on future merges.**

**New non-upstream file (no merge risk):**
- `combo/rando/CrossForeign.h` — header-only foreign-item marker map (`namespace ComboRando`), backed
  by `saves/combo/slot{N}.foreign.json`. Schema is per-game-keyed (`oot`/`mm`) check→{itemGame,
  itemName,displayName}. `itemName` is in the **destination** game's namespace (OOT English names,
  MM `RI_*` spoilerNames) since that game grants it. Defines the two sentinel name constants
  (`kForeignSentinelNameOOT = "Combo Foreign Item"`, `kForeignSentinelNameMM = "RI_COMBO_FOREIGN"`).

**Sentinel enum/table additions (appended — keep before the terminators so existing values/save data
are unchanged):**
- `soh/soh/Enhancements/randomizer/randomizerEnums/RandomizerGet.h` — `RG_COMBO_FOREIGN` before `RG_MAX`.
- `soh/soh/Enhancements/randomizer/item_list.cpp` — `itemTable[RG_COMBO_FOREIGN]` entry (harmless
  blue-rupee GIEntry; English name "Combo Foreign Item" → auto-registered in `itemNameToEnum`). Never
  granted — only resolved defensively by `GetFinalGIEntry`/`RetrieveItem` before the divert.
- `mm/2s2h/Rando/Types.h` — `RI_COMBO_FOREIGN` before `RI_MAX_TRAP`.
- `mm/2s2h/Rando/StaticData/Items.cpp` — `RI(RI_COMBO_FOREIGN, …)` entry (spoilerName "RI_COMBO_FOREIGN"
  via the `#id` macro; RITYPE_JUNK, blue-rupee model).

**combo (`combo/ComboShip.cpp`, `Combo_OnGenerate`):**
- After the fill, writes the foreign map (`WriteForeignFromAnnotations`) from the spoiler's `"foreign"`
  array, then builds the OOT/MM apply payloads with each foreign check's slot **overwritten by that
  game's sentinel name** (so the check's own game places the sentinel; the spoiler keeps the real
  foreign item names for readability).

**soh send interception + real grant (`hook_handlers.cpp`, COMBO_BUILD-guarded):**
- `RandomizerOnPlayerUpdateForRCQueueHandler` — new branch: when `loc->GetPlacedRandomizerGet() ==
  RG_COMBO_FOREIGN`, calls `OOT_SendForeignCheck` (enqueue mailbox to the item's home game, "Sent to
  Termina" toast, mark `RCSHOW_COLLECTED` + tracker recalc so it never re-queues) instead of queueing
  a local grant. Per-slot foreign map is cached (`OOT_LookupForeign`).
- `RandomizerOnPlayerUpdateForCrossMailboxHandler` — placeholder blue rupee replaced with the real
  grant: `itemNameToEnum[itemName]` → `RetrieveItem(rg).GetGIEntry_Copy()` →
  `GiveItemEntryWithoutActor`, plus a "Received from Termina" toast.
- Added `#include "rando/CrossForeign.h"`.

**mm send interception + real grant (`Rando/MiscBehavior/CheckQueue.cpp`, COMBO_BUILD-guarded):**
- `CheckQueue` giveItem lambda — new branch on the **raw** `randoSaveCheck.randoItemId ==
  RI_COMBO_FOREIGN` (before `ConvertItem`): marks obtained, calls `Rando_SendForeignCheck` (enqueue +
  "Sent to Hyrule" toast + `SaveManager_SaveCurrentForCombo`), and returns without granting.
- `Rando_CrossMailboxDrain` — placeholder blue rupee replaced with `GetItemIdFromName(itemName)` →
  `Rando::GiveItem(ri)`, plus a "Received from Hyrule" toast.
- Added `#include "rando/CrossForeign.h"`.

**Known limitation (functional polish, not blocking):** the foreign map's `displayName` currently
falls back to the raw spoiler name, so MM-bound items show as `RI_*` in the "Sent/Received" toasts
(OOT-bound items already show English names). Improving requires the per-game dumps to carry a
human-readable display name. Tracked for a later pass.

**Runtime-verified 2026-06-05:** opened a foreign OOT chest (Deku Tree Map Chest holding
`RI_MAGIC_JAR_BIG`) → "Sent to Termina" toast → portal to MM → mailbox entry `delivered: true`
(MM's drain granted it). Full Increment 6 loop confirmed end-to-end.

## Cross-world fill rework: advancement flags + oracle lookup maps (2026-06-12)

**Why:** the combined fill was rewritten (combo-owned `combo/rando/CrossWorldRando.h`) from
"logic-place every pool item with a full oracle round-trip each" to the SoH-shaped assumed fill:
logic-place only advancement items in batches, fast-fill junk, and fix the semantic bug where the
assumed set included already-placed items (placed items are now collected by a driver-level
cross-game sphere fixpoint — required because foreign placements can't be represented in either
game's native state). Measured: 82s → ~6.5s per generate (Debug, 1151 checks), and the silent
place-anywhere fallback is deleted (loud `result.error` after 10 failed passes instead).

**`soh/soh/OTRGlobals.cpp` (`SOH_DumpRandoStaticData`, 2 sites):** each check entry now also emits
`"advancement": RetrieveItem(vanillaRG).IsAdvancement()` so the combo fill can partition the pool.
Inside the existing ComboShip export block.

**`mm/2s2h/BenPort.cpp` (`MM_DumpRandoStaticData`):** same flag, MM predicate mirrors
GlitchlessLogic's progression test: `randoItemType != RITYPE_JUNK && != RITYPE_HEALTH`.

**`mm/2s2h/BenPort.cpp` (oracle block):** added build-once function-local-static lookup maps
`Combo_MM_SpoilerNameToItemId` / `Combo_MM_CheckNameToCheckId`; `Combo_MM_Rando_SetOwnedItems` and
`Combo_MM_Rando_PlaceItem` use them instead of per-name linear scans over `StaticData::Items` /
`Checks` (SetOwnedItems runs once per reachability query — the fill's hot path). Plus
`#include <unordered_map>` at the top. All inside the existing ComboShip export blocks.

**On future merges:** if upstream reshapes `RandoItemType`, `StaticData::Items/Checks`, or SoH's
`Item::IsAdvancement`, re-check the dump flag predicates and the two lookup-map builders.

## Foreign OOT items render real models in the MM world (2026-06-13)

**Why:** the mirror of the OOT-side foreign rendering (commit `164460dce`). An MM check holding the
foreign sentinel (`RI_COMBO_FOREIGN`, an OOT-bound item) drew a blue rupee because `Rando::DrawItem`
had no case for it. Now it renders the real OOT model via the same cross-RM mechanism OOT already
uses for MM items, just in the opposite direction (`"__OTR__@oot:"` paths resolved against OOT's
resident ResourceManager). All real logic is combo-owned; the game-source footprint is one guarded
function plus one guarded include + case.

**`soh/src/code/z_draw.c` (vendored, COMBO_BUILD-guarded — preserve on future soh merges):** added a
self-contained `GetItem_GetDrawTableEntry(drawId, outDlists, maxDlists, outXluStart, outScale)`
immediately after `GetItem_Draw`. The exact OOT analog of MM's same-named function
(`mm/src/code/z_draw.c`, added earlier for the reverse direction): it decodes one `sDrawItemTable`
row into submission-ordered OTR dlist paths + OPA/XLU split + optional uniform scale, for the
"self-contained" draw funcs only (`GetItem_DrawOpa0`/`Opa0Xlu1`/`Xlu01`/`EggOrMedallion`/`Compass`/
`MaskOrBombchu`/`MagicArrow`/`Opa10Xlu2`/`Opa1023`/`Opa10Xlu32`/`SmallRupee`(0.7 scale)/`BulletBag`/
`Wallet`). Funcs needing extra runtime state (segment-8 scrolls, billboard, grayscale, per-instance
prim/env globals, special matrices) return 0 → MM falls back to its sentinel. No original lines
moved/deleted. On future merges: if upstream changes the `sDrawItemTable` draw-func set or row
layout, re-check the func→order mapping here.

**Combo-owned (no further vendored churn):**
- `combo/menu/ComboItemDrawOOT.h` — soh.dll exports `OOT_GetItemDrawInfo` / `OOT_GetItemAnimDrawInfo`
  (C ABI in `ComboItemDrawABI.h`). Mirror of `ComboItemDrawMM.h`. Resolves the foreign map's English
  `itemName` → `itemNameToEnum` → `RetrieveItem(rg).GetGIEntry_Copy().gid` → `GetItem_GetDrawTableEntry`.
  The anim export always returns 0 (OOT has no skeletal-animated foreign class). Included once from
  `soh/soh/Enhancements/randomizer/item_list.cpp` under COMBO_BUILD (mirror of the `ComboItemDrawMM.h`
  include in `mm/2s2h/BenPort.cpp`).
- `combo/menu/ComboForeignDrawMM.h` — 2ship.dll consumer `MM_DrawComboForeign(RandoCheckId)`. Mirror
  of `Randomizer_DrawComboForeign` (`soh/.../draw.cpp`): `MM_LookupForeign` → `Combo_ResolveSym("soh",
  "OOT_GetItemDrawInfo")` → route paths with `"__OTR__@oot:"` → submit OPA/XLU layers (per-check
  per-slot cache + sentinel fallback). MM passes the `RandoCheckId` straight into `Rando::DrawItem`,
  so no GetItemEntry-stamping analog is needed.

**`mm/2s2h/Rando/DrawItem.cpp` (port code, COMBO_BUILD-guarded):** `#include "ComboForeignDrawMM.h"`
(outside the `extern "C"` block) + a `case RI_COMBO_FOREIGN: MM_DrawComboForeign(randoCheckId);` in
`Rando::DrawItem`.

## Cross-world pool: inject settings-added skill items (2026-06-22)

**Why:** The cross-world dump (`SOH_DumpRandoStaticData`) builds the combined fill's item pool from each
check's **vanilla** item (`loc->GetVanillaItem()`). That silently omits every item the *settings ADD* to
the pool — most importantly the shuffled "skill" items: `RG_OPEN_CHEST`, `RG_SPEAK_*`, `RG_CLIMB`,
`RG_CRAWL` (when `RSK_SHUFFLE_OPEN_CHEST` / `_SPEAK` / `_CLIMB` / `_CRAWL` are on). Those grant the logic
flags `CAN_OPEN_CHEST` / `CAN_SPEAK_*` etc. — and **every chest, deku scrub, and shop check gates on
them** (e.g. `logic.cpp` chest access = `CheckRandoInf(RAND_INF_CAN_OPEN_CHEST)`). With the items absent
from the pool, the oracle never grants the flags, so all chests/scrubs/shops are logically unreachable
(OOT showed 145/470 reachable with a "full" inventory), and the assumed fill dead-ends. Standalone SoH
works because it fills from the real `GenerateItemPool()`, which adds these items; our combined fill took
a vanilla-per-check shortcut that drops them.

**Vendored (`COMBO_BUILD`-guarded, `soh/soh/OTRGlobals.cpp`):** after the per-check dump loop, inject the
enabled skill items into the emitted pool, overwriting an equal number of junk slots so items stay 1:1
with checks. Swim/Grab need no injection (they map to Progressive Scale/Strength, already carried by the
vanilla pool). Verified: OOT reachable 145→460, seeds 1234–1238 generate (5/5).

**Known limitation / follow-up:** RESOLVED — superseded by the real-pool rework below (2026-07-07),
which sources the pool from `GenerateItemPool()` and deletes this skill-injection block.

## Cross-world pool: real generated pool + confinement fidelity (2026-07-07)

**Why:** The skill-injection above only patched 4 item families. Every other settings-added item that is
not a check's vanilla item was still dropped (OOT: Triforce pieces, WinCon Triforce, Skeleton Key, Roc's
Feather, ocarina buttons, mask-quest masks, magic-bean pack, progressive identity/counts; MM: Boss/Enemy
Souls, Clock items, ocarina buttons, swim, bonus songs, Tycoon wallet, Triforce). Missing advancement
items → unreachable locations. Separately, the cross fill ignored placement **confinement** (own-dungeon
keys/boss keys, dungeon rewards, restricted songs, MM stray fairies), shuffling them anywhere.

**Fix — source the pool from each game's real generator, confine via each game's own code:**
- `soh/.../3drando/fill.cpp`: extracted the restricted-song block into `PlaceRestrictedSongs()` (pure
  extract-method, `Fill()` unchanged) and added `COMBO_BUILD`-guarded `ComboFillConfined()` — it *calls*
  Fill()'s own functions (`GenerateItemPool`, `RandomizeDungeonRewards`, per-dungeon `RandomizeOwnDungeon`,
  `PlaceRestrictedSongs`, `RandomizeDungeonItems`), skipping shops/entrances/Link's Pocket and the free
  Assumed/FastFill. Temp `GetMinVanillaShopItems` is injected for reachability then erased (mirrors
  Fill()'s entrance-validation trick). Declared in `fill.hpp`.
- `soh/.../OTRGlobals.cpp` `SOH_DumpRandoStaticData`: runs `ComboFillConfined()`, then partitions
  `allLocations` by `GetItemLocation(rc)->GetPlacedRandomizerGet()` into `fixed[]` (confined) vs `checks[]`
  (empty/fillable), and emits the residual `itemPool` as `pool[]`. Skill-injection block deleted.
- `mm/2s2h/BenPort.cpp` `MM_DumpRandoStaticData`: calls upstream `PreplaceConfinedItems(checkPool,
  itemPool)`, captures the confined placements (checkPool diff → `RANDO_SAVE_CHECKS`) as `fixed[]`, emits
  the reduced `itemPool` as `pool[]` and reduced `checkPool` as `checks[]`.
- `combo/rando/CrossWorldRando.h`: dump schema gains `pool[]` (real item pool) and `fixed[]` (locked
  pre-placements); `parsePool` reads them (falls back to per-check `vanillaItem` for an older DLL). Locked
  placements are seeded into `placements`/`filledChecks` each pass so `reachableFixpoint` credits them
  when their check is reached (collected-in-place, unlike owned-from-start Link's Pocket).

**Invariant (corrected 2026-07-29 — see "Pool/check balance" below):** the combo fill enforces
`items == checks` PER GAME. The dumps deliberately over-supply and the over-supply is **progression**,
not junk, so reconciling it means sacrificing junk to make room. Shuffled shopsanity slots aren't in
`itemPool` (`CountEmptyLocations(false)` excludes shops), so the OOT dump adds each shuffled shop slot's
vanilla buy item to `pool[]`. Link's Pocket is excluded from the dump entirely — it stays owned by
`SOH_GetForcedPlacements`, which reserves its item out of `pool[]`.

## Pool/check balance: only JUNK may ever be discarded (2026-07-29)

**The bug this replaced.** The old invariant above read "*`pool.size() >= checks.size()` … surplus is
junk … that the cross fill drops*". That premise was false, and it made a truncating `for` loop look
safe. A reported seed (masterSeed 1568694522, No Logic both games, ALR on) silently lost three OOT
advancement items — `Volvagia's Soul`, `Nocturne of Shadow`, `Water Temple Boss Key` — leaving
`Volvagia` (Goron's Ruby), `Fire Temple Volvagia Heart Container` and the Water Temple reward
permanently unobtainable while generation reported success.

**Why the pool exceeds the checks.** Both generators add items that have no vanilla location *precisely
because they are special*, and every one is progression:
- MM (`Rando/Logic/GeneratePools.cpp`): progressive sword `:158`, hero shield `:159`, boss souls
  `:164-171`, enemy souls `:174-178`, clock items `:181-196`, swim `:199-201`, progressive wallet `:226`,
  **20x `RI_TRIFORCE_PIECE`** `:230-236`, skeleton key `:238` (+27), minus starting items whose locations
  remain `:281-287` (−18) = **+9**. Excluded checks (`:139-149`) push the item but not the check: +1 each.
  2Ship reconciles in `MiscBehavior/OnFileCreate.cpp:91-137`; the dump only mirrored the pad direction.
- OOT: `ComboFillConfined` runs `FillExcludedLocations()` (`fill.cpp:1565`), which places a *fresh*
  `GetJunkItem()` so the location moves to `fixed[]` while its pool item stays (+1 each); plus
  `RC_LINKS_POCKET`, counted in `locCount` but omitted from `checks[]` (+1). Stock soh discards its
  leftover safely at `fill.cpp:1505` only because `:1497-1499` extracts every `IsAdvancement()` item first.

**The rules.**
1. **Only items whose native category is `JUNK` may be discarded** — never advancement, hearts, masks,
   keys or tokens. If the surplus can't be absorbed by `JUNK` alone, generation fails loudly.
2. **No Logic constrains PLACEMENT, never MEMBERSHIP.** It may put any item on any check, including
   unreachable ones (validation tolerates that outside `ALL_REACHABLE`). It is never licence to omit an
   item. "Anywhere" is not "nowhere".

**Implementation.**
- `pool[]` entries now carry `category` (`OTRGlobals.cpp` `comboCategory`, `BenPort.cpp` `categoryName`)
  — a stable string from each game's own taxonomy (OOT `GetItemCategory`, MM `RandoItemType`), which are
  the same 7 categories modulo MM's `mask`/`strayFairy`. The old single `advancement` bool fused junk with
  hearts and traps, so "only junk" was not expressible; `advancement` is retained as the orthogonal axis
  (it selects the fill *phase*, not discardability). Unknown/absent category => never discardable.
- `CrossWorldRando.h` balances per game after the forced-placement block, before `CwRng rng(masterSeed)`:
  trims surplus `JUNK` most-duplicated-name-first (RNG-free, so the seeded stream can't shift), pads a
  deficit with cloned junk, hard-fails if `JUNK` runs out. Per-game rather than global on purpose: under
  global-only an OOT surplus and an MM deficit cancel and the defect stays invisible.
- Phase B's stream is `fastFillItems` (it holds junk *and* relaxed OOT advancement; the old name
  `junkToPlace` asserted the discarded tail was junk while it discarded a boss key). A `stable_partition`
  puts advancement ahead of junk with a named `mustPlace` boundary, so the truncatable tail is junk by
  construction. This does not narrow No Logic's freedom: `allChecks` is the uniformly shuffled sequence,
  so advancement still takes a uniformly random subset of the free checks.
- Any leftover that isn't `JUNK`, any unfilled check, or `ji < mustPlace` is a hard failure (returns
  `!success` -> the caller's `kFillAttempts` reroll -> a loud user-visible error), not a warning.
- Post-fill backstop: the full pool multiset must appear in `placements`, checked per pass ahead of the
  validation fixpoint. Non-`JUNK` residue is reported by name — this is the assertion that would have
  named the three lost items. Guards key on **category**, never on `advancement`: a Heart Container is
  `advancement == false`, so an advancement-keyed guard would have let a stranded heart pass.
- Deleted the Link's Pocket junk filler: the dump's pool already carries LP's item, so the reservation is
  self-balancing and the filler left a permanent +1 surplus.

**Seed compatibility:** every existing seed string now yields different placements — removing surplus
items changes `cwShuffle`'s draw count, and no correct fix avoids that. Headless <-> in-game parity is
preserved (all logic is in the shared header).

**Known follow-up:** Heart Containers stay `advancement == false` (`comboIsAdv`'s deliberate demotion);
`category == HEALTH` is what protects them from discarding. They can still land on an unreachable check
in relaxed modes. Revisit only if that becomes a real complaint.

## Cross-world Link's Pocket placement (2026-06-21)

Link's Pocket is a rando-only OOT check with no vanilla item, so it's absent from the cross-world
dump and the combined fill never placed it — leaving it unset, which crashed save creation
(`Item_Give(0xFF)` assert) and ignored `RSK_LINKS_POCKET`.

- `soh/.../OTRGlobals.cpp`: new `SOH_GetForcedPlacements` returns Link's Pocket's item. For the
  dungeon-reward case it now reads the item `RandomizeDungeonRewards` already placed at
  `RC_LINKS_POCKET` (inside the preceding `SOH_DumpRandoStaticData`), instead of re-rolling a separate
  LCG. The old re-roll disagreed with the fill's pick, so one dungeon reward was orphaned (nowhere in
  the spoiler → altar hint "an unknown place") and another duplicated. Non-dungeon-reward modes
  (advancement/any/nothing) unchanged.
- `soh/.../savefile.cpp`: `StartingItemGive` skips an unresolved (ITEM_NONE/MOD_NONE) item instead of
  asserting — safety net for any residual unplaced save-creation check.
- `combo/rando/CrossWorldRando.h` + `ComboShip.cpp`: the fill reserves forced items out of the pool,
  treats them as owned-from-start for logic, and appends them to the OOT placements.

## Cross-game items: immediate dual-context delivery (replaces the JSON mailbox) — issue #3 (2026-06-19)

**Why:** the cross-world randomizer delivered a foreign item (an item whose home is the *other*
game) via a JSON "mailbox" (`combo/rando/CrossMailbox.h` + `saves/combo/slot{N}.mailbox.json`) that
the target game drained **per-frame, only while that game was active**. So an item never landed
until you switched into the target game, on a disk stash + poll. Under eager-MM-boot both games'
`gSaveContext` are always resident (one active, one dormant), so we now grant the item into the
**dormant target game's resident save immediately** at detection — no stash, no poll — and persist
it then and there (survives quitting before ever switching games). The same "deliver item X to
game G" mechanism also serves networked co-op: a collected foreign item is broadcast and routed to
each teammate's correct game regardless of which game they're currently in.

**Footprint:** net vendored complexity went **down** — the JSON mailbox and both per-frame drain
handlers (`Rando_CrossMailboxDrain`, `RandomizerOnPlayerUpdateForCrossMailboxHandler`) and all their
hook registration/zeroing plumbing were deleted. `CrossMailbox.h` is gone; its `GameId` enum moved
into `combo/rando/CrossForeign.h` (which stays — still maps each check → foreign item + target game
at detection). The routing **policy** lives in the combo layer; only the irreducible
grant-into-own-save shims live in the DLLs.

**Key insight (de-risks the dormant grant):** save-only grant primitives already exist on both
sides and never touch `gPlayState`, so a frozen dormant play state is safe — MM
`GiveItemForOracle` (the fill oracle's headless grant, `BenPort.cpp`) and OOT `Randomizer_Item_Give`
(`randomizer.cpp`, save-direct; `Magic_Fill` ignores `play`, `Rupees_ChangeBy` null-guards
`gPlayState`). We deliberately do **not** use `Rando::GiveItem`/`GiveItemEntryWithoutActor` (their
`Item_Give` paths stage onto a live play state).

**Dormant rupee cap (`soh/src/code/z_parameter.c`, COMBO_BUILD-guarded):** `Rupees_ChangeBy`'s
null-`gPlayState` branch skips the wallet cap, so MM-found OOT rupees could push the balance past 1900
and crash `Interface_Draw` (`digitTextures[]` out of bounds). It now clamps to `CUR_CAPACITY(UPG_WALLET)`,
and `Interface_Update` clamps again so already-overflowed saves recover.

**Paused-save flush (#214, `soh/soh/OTRGlobals.cpp`, `soh/soh/Network/Anchor/Anchor.cpp`,
`mm/2s2h/BenPort.cpp`, COMBO_BUILD-guarded):** when a game was played and then parked behind the other,
its play state is still live, so rupee grants go into `rupeeAccumulator` (OOT: magic upgrades into a
pending `MAGIC_STATE_FILL`; MM: refills into `magicToAdd`). Only the interface tick drains these, it never
runs while parked, and saves skip them — so quitting from the other game lost the grant. Rule: **every
save taken while a game is not foreground calls its flush helper first.** OOT's
`Combo_FlushDormantAccumulators` (rupees clamped to the wallet, magic set to the fill target) runs in
`Combo_GrantResolvedOOT` (when OOT isn't foreground), `Anchor::PumpDormant`, and the Mask Shop switch
save. MM's `Combo_MM_FlushAccumulators` (lifted out of `Combo_MM_GiveDormantResolved`, unchanged) runs
there, in `MM_RaiseSharedTier`'s live-play-state branch (when MM isn't foreground), and in the Clock Tower
portal return save.

**`soh/soh/OTRGlobals.cpp` (vendored, COMBO_BUILD-guarded):** four new exports —
`SOH_GrantCrossItem` (resolve OOT English name → `Randomizer_Item_Give` → `SaveManager::SaveFile`),
`SOH_MarkForeignObtained` (mark a foreign OOT check collected, save-only, for network idempotency),
and the setters `SOH_SetCrossDeliver` / `SOH_SetMarkForeignObtained` storing the launcher routing
callbacks `gComboCrossDeliver` / `gComboMarkForeignObtained`. `declspec` follows `extern "C"`.

**`mm/2s2h/BenPort.cpp` (vendored, COMBO_BUILD-guarded):** the MM analogs — `MM_GrantCrossItem`
(resolve RI_* via the existing `Combo_MM_SpoilerNameToItemId` map → `GiveItemForOracle` →
`SaveManager_SaveCurrentForCombo`), `MM_MarkForeignObtained` (set `RANDO_SAVE_CHECKS[].obtained`
via the existing `Combo_MM_CheckNameToCheckId` map), and the `MM_SetCrossDeliver` /
`MM_SetMarkForeignObtained` setters with their `gMMCombo*` globals.

**Detection rewire (vendored, both COMBO_BUILD-guarded, net reduction):**
`soh/.../randomizer/hook_handlers.cpp` `OOT_SendForeignCheck` and
`mm/2s2h/Rando/MiscBehavior/CheckQueue.cpp` `Rando_SendForeignCheck` now call the cross-deliver seam
+ the Anchor broadcast instead of `ComboRando::Enqueue`. Drains + `InitCrossMailboxDrain` and its
registrations in `Rando.cpp` / `MiscBehavior.{cpp,h}` were removed.

**Networked path (combo-owned + minimal vendored):** a ComboShip-private `COMBO_CROSS_ITEM` packet
(the public hm64 server relays unknown types peer-to-peer — no server change). MM side lives in the
combo-owned `MMAnchor.{h,cpp}` (`SendPacket_CrossItem`/`HandlePacket_CrossItem` + dispatch +
`MMAnchor_BroadcastCrossItem`). **OOT side** (`soh/soh/Network/Anchor/Anchor.cpp`, vendored,
COMBO_BUILD-guarded) is kept minimal: cross-item send/receive are *free functions* over Anchor's
public members, so the only edit to the vendored `Anchor` class is **one** dispatch branch — no new
member methods. Both receive handlers guard own-clientId echo + team, then route through
`gComboCrossDeliver` (grant into target) and `gComboMarkForeignObtained` (mark source check, so the
receiver won't physically collect it later and double-deliver). The grant exports bypass the
check-collect path, so applying a received item never re-broadcasts.

**`combo/ComboShip.cpp` / `combo/rando/CrossForeign.h` / `CrossWorldRando.h`:** the
`DeliverCrossItem` + `MarkForeignObtained` dispatchers (route `targetGame`/`srcGame` 0=OOT/1=MM to
the right DLL), registered into both DLLs before `SOH_Init`. `CrossForeign.h` gained the `GameId`
enum; `CrossWorldRando.h` now includes it directly. Debug tools (`debugconsole.cpp` `cross_send`,
`SaveEditor.cpp` cross-send button) were repointed to the deliver seam.

**Known limitation (accepted, co-op race):** if both teammates physically collect their own copy of
the same foreign check before the sync arrives, the target item can be granted twice (counted items
double) — the same class of race the same-game item sync (2c) already tolerates.

**On future merges:** if upstream restructures the Anchor receive dispatch, re-apply the single
`COMBO_CROSS_ITEM` branch; the handlers themselves are COMBO_BUILD free functions that don't depend
on Anchor internals beyond its public members.

**Save-slot note (added on cherry-pick to `fix/randomizer-improvements`):** the foreign map is
written once per seed to canonical slot 0 but looked up at runtime by `gSaveContext.fileNum`;
`LoadForeignForGame` falls back to slot 0 when the per-slot file is absent so saves in File 2/3
still resolve foreign items (names + models). The immediate-delivery grant targets the resident
save by `fileNum` directly, so it is unaffected.

## Non-blocking combo generation: worker thread + file-select driven (2026-06-27)

**Why:** combo generation ran synchronously on the render thread, freezing the game (no music, no
progress) for its whole duration. Stock SoH stays responsive by running the fill on a worker thread
while the main loop keeps running (it polls `Randomizer_IsGenerating()` in `FileChoose_UpdateRandomizer`;
since 2026-09-28 a combo flag folded into `IsRandoGenerating()` replaces the old `RandoGenerating` CVar,
swaps to gallop music, draws "Generating…", plays a fanfare). Combo couldn't naively copy that: its
fill calls into the single-threaded game DLLs (dumps, oracles, and the `gSaveContext`-mutating
apply), and a prior whole-pipeline-off-thread attempt crashed.

**Design:** split the pipeline. The launcher (`combo/ComboShip.cpp`) runs dump→fill→playthrough on a
worker thread (`g_GenerateThread`) and stashes the result; the `gSaveContext` **apply** runs on the
main thread via `Combo_FinalizeGenerate`, polled each frame from the file-select loop. Generation is
hard-gated to the file-select screen so the worker can't race a live game tick. The launcher owns the
single `ComboGenProgress` and shares a read-only pointer with soh.

**Vendored `soh` deviations:**
- `OTRGlobals.cpp`/`.h`: new combo exports `SOH_TriggerComboGenerate` (now arg-less; reads the
  `gGeneral.ComboSeed` CVar, gates on + sets `RandoGenerating`), `SOH_SetComboProgressPtr` /
  `SOH_GetComboGenProgress` / `SOH_GetComboGenPercent`, `SOH_SetOnComboFinalizeCallback` /
  `SOH_PollComboFinalize`, and `SOH_IsOnFileSelect` (matches `gGameState->main == FileChoose_Main`,
  since `::init` is cleared after init). The generate-request callback type changed to
  `void(*)(const char*)`.
- `z_file_choose.c` (`COMBO_BUILD`-guarded): `RSM_GENERATE_RANDOMIZER` → `SOH_TriggerComboGenerate`;
  `RSM_OPEN_RANDOMIZER_SETTINGS` → `SOH_OpenComboRandoSettings()` → comboui export
  `ComboUI_OpenRandomizerSettings()` (opens the combo menu on its Randomizer tab; the menu's
  visibility is object-state, so setting `gOpenWindows.Menu` no longer works); the
  `FileChoose_UpdateRandomizer` "generating" branch polls `SOH_PollComboFinalize` and clears
  `RandoGenerating` when done; a "Generating… XX%" line is drawn from `SOH_GetComboGenPercent`.

**On future merges:** if upstream restructures the file-select randomizer menu (`RSM_*` actions) or
`FileChoose_UpdateRandomizer`, re-apply the two action repoints + the finalize poll. If `GameState`'s
`main` field or `FileChoose_Main` moves, re-check `SOH_IsOnFileSelect`.

### Closing the window mid-generate (2026-10-08)

**Why:** pressing X during generation made the app look hung. The window stopped drawing, but the
shutdown's `g_GenerateThread.join()` waited for the whole fill, retries included.

**Design:** `ComboGenProgress::cancel`, set by the shutdown block just before the join. The worker
polls it between DLL calls: `CrossWorldCombinedFill` (pass, prereq-try and placement loop heads,
before validation), `PareDownPlaythrough` (per candidate) and `RunComboFill` (each attempt, around
the fill, pare-down and playthrough, and before the spoiler is assembled). No thread is killed and
nothing throws. Headless `comborando` passes `progress = nullptr`, so it never sees a cancel.

**After a cancel:** it is a failed generation. It is never retried and never relaxes constraints or
budgets. The MM oracle session and the menu goal are restored, no seed is bound
(`g_ConsolidatedJson`/`g_Finalize*`/`g_ComboPendingFinalize` untouched), and no spoiler is written.
A cancel that lands during the spoiler write lets it finish; that file belongs to no save.
`RandoGenerating` stays 1 on disk and `BootCommands_Init` clears it on the next boot. soh's own
`randoThread` is out of scope: in combo only the debug console can start it (the menu button and
its joiner are `#ifndef COMBO_BUILD`).

## Consolidated combo spoiler: share/drop + remember-seed + sphere hints (2026-06-28)

**Why:** combo generation scattered per-seed data (`slot{N}.foreign.json`, `slot0.playthrough.txt`)
and kept the result only in memory — no sharing, no remembering, regenerate every session. Now one
consolidated `Randomizer/save{N}-Randomizer-<hash>.json` (+ a `Randomizer/Last-Generated-Randomizer.json`
pending file) holds everything (both games' settings, placements, foreign map, structured playthrough,
hash); it's the runtime foreign source, the remembered seed, the shareable drag-drop artifact, and the
hint data. Mostly combo-owned (`combo/ComboShip.cpp`, `combo/rando/CrossForeign.h`,
`combo/gui/ComboMenu.*`, `ComboGenProgress.h`). Vendored deviations:

- **`soh` `OTRGlobals.cpp`/`.h`** — new combo exports: `SOH_DumpRandoSettings`/`SOH_RestoreRandoSettings`
  (CVar-block snapshot/restore so a dropped seed reproduces cross-machine), `SOH_PrepRandoContext`
  (refactored out of `SOH_DumpRandoStaticData`'s prep so reload/drop can build the settings-scoped pool
  before re-applying placements — the dump now calls it), `SOH_RequestComboReload`/
  `SOH_SetOnComboReloadCallback` (launcher reload seam), `SOH_GetActiveFileNum`, and
  `Combo_SOH_GetObtainedChecks` (hint state).
- **`soh` `randomizer.cpp`** — `Rando_HandleSpoilerDrop` also accepts `fileType=="Ship2ShipRandomizer"` (and the older `"ComboShipRandomizer"`)
  (sets `CVAR_GENERAL("ComboDroppedFile")`). The native SoH spoiler branch is compiled out under
  `COMBO_BUILD` (2026-10-09): such a file has no MM half, and parsing it set `SpoilerLoaded`, which
  could enable Start Randomizer after a failed combo generation. `OTRGlobals.cpp` also clears a leftover `SpoilerLog` CVar at boot.
- **`soh` `z_file_choose.c`** (`COMBO_BUILD`) — `FileChoose_UpdateRandomizer` reloads a dropped combo
  file (priority) or the remembered pending seed (first frame) via `SOH_RequestComboReload`.
- **`mm` `BenPort.cpp`** — `MM_DumpRandoSettings`/`MM_RestoreRandoSettings` (MM options are CVar-backed;
  restore runs before `MM_InitRandoSaveFile`) and `Combo_MM_GetObtainedChecks` (hint state).

**On future merges:** the apply/prep must stay main-thread (the worker only computes). If upstream
changes the rando settings/option CVar scheme, re-check the dump/restore. If the spoiler-drop handler
or `FileChoose_UpdateRandomizer` is restructured, re-apply the combo `fileType` accept + the reload
routing.

## MM starting items + OOT items in MM shops (issues #39 #40, 2026-07-01)

**Why:** The combo MM save is created headless by `MM_InitRandoSaveFile`, which stored starting
items but never granted them (#39). And `EnGirlA_RandoBuyFunc` granted shop items directly, bypassing
the `RI_COMBO_FOREIGN` cross-delivery that `CheckQueue` uses, so OOT items bought in MM shops were
never delivered or saved (#40).

**Vendored (`COMBO_BUILD`-guarded):**
- `mm/2s2h/BenPort.cpp` — `MM_InitRandoSaveFile` now calls `Rando::GrantStartingItems()` with
  `gPlayState` forced `NULL`, baking items into the save like native `OnFileCreate` (whose `Item_Give`
  null-guards make it headless-safe). The forced `NULL` defends against a stale eager-boot `gPlayState`.
- `mm/2s2h/Rando/MiscBehavior/CheckQueue.cpp` + `MiscBehavior.h` — `Rando_SendForeignCheck` exposed as
  `Rando::MiscBehavior::SendForeignCheck` for reuse.
- `mm/2s2h/Rando/ActorBehavior/EnGirlA.cpp` — `EnGirlA_RandoBuyFunc` routes `RI_COMBO_FOREIGN` through
  `SendForeignCheck` (sets `obtained`+`cycleObtained`, skips local give).
- `mm/2s2h/Rando/ConvertItem.cpp` — `IsItemObtainable` gains a `RI_COMBO_FOREIGN` case
  (`!hasObtainedCheck`); without it foreign shop items stayed obtainable and restocked/re-delivered.

## Foreign items: full get-item presentation + model coverage + spoiler names (issues #4 #2 #1, 2026-07-07)

**Why:** a foreign check (holding the OTHER game's item) used to divert BEFORE the get-item pipeline —
instant/silent, blue-rupee sentinel model, no held-up animation, and the consolidated spoiler listed
the sentinel name. Now a foreign item is presented in the collecting game like a native item (real
model, real name, held-up animation gated by the skip-animation setting), and only the grant is
diverted cross-game.

**Foreign-item importance carried across (drives the animation):** the per-game dumps now emit an
`advancement` flag per item (`soh/.../OTRGlobals.cpp` `SOH_DumpRandoStaticData` items array;
`mm/2s2h/BenPort.cpp` `MM_DumpRandoStaticData`). The combo generator maps it into the foreign array
(`combo/ComboShip.cpp`), and it rides in `ComboRando::ForeignItem::advancement`
(`combo/rando/CrossForeign.h`). KNOWN SIMPLIFICATION: importance is binary (advancement vs not), so a
foreign lesser/token/small-key over-animates vs its native 3-tier skip behavior — cosmetic only.

**OOT (`COMBO_BUILD`-guarded — preserve on merges):**
- `Enhancements/randomizer/item_list.cpp` — `RG_COMBO_FOREIGN` entry is now `MOD_RANDOMIZER` with
  `textId = TEXT_RANDOMIZER_CUSTOM_ITEM` so it flows through the normal get-item presentation + custom
  message (draw func already `Randomizer_DrawComboForeign`).
- `Enhancements/randomizer/hook_handlers.cpp` — `RandomizerOnPlayerUpdateForRCQueueHandler` no longer
  diverts foreign early; it overrides the get-item category by home-importance. `OOT_SendForeignCheck`
  replaced by `OOT_DeliverForeign(rc)` (cross-deliver + Anchor share + toast only; guarded against
  `RC_UNKNOWN_CHECK`), called at grant time. item00 guard tightened to genuinely-empty MOD_NONE.
- `Enhancements/randomizer/randomizer.cpp` — `Randomizer_Item_Give` intercepts `RG_COMBO_FOREIGN` at
  the top → `OOT_DeliverForeign(comboForeignCheck)`, no local grant. Single choke for both the held-up
  and dropped-collectible paths.
- `Enhancements/randomizer/Messages/ItemMessages.cpp` — `BuildComboForeignMessage` (foreign
  `displayName` in the get-item textbox).
- `Network/Anchor/HookHandlers.cpp` — `OnItemReceive` skips broadcasting `RG_COMBO_FOREIGN` (the real
  cross-item is shared via `OOT_DeliverForeign`'s `Anchor_BroadcastCrossItem`).
- `src/code/z_draw.c` — `GetItem_GetDrawTableEntry` exposes `GetItem_DrawSkullToken` (static body,
  animated flame dropped) so GS tokens render cross-game.

**MM (`COMBO_BUILD`-guarded — preserve on merges):**
- `2s2h/Rando/MiscBehavior/CheckQueue.cpp` — the foreign branch presents (name + get-item cutscene
  when important) then `SendForeignCheck`s instead of returning early; `ShouldShowForeignCutscene`
  helper; emplace `showGetItemCutscene` foreign override.
- `src/code/z_draw.c` — `GetItem_DrawSkullToken` static-body case (symmetry).

**Combo-owned (no merge risk):** `combo/menu/ComboItemDrawMM.h` — `MM_FillOwlDrawInfo` renders owl
statues via `gOwlStatueOpenedDL` (held-up position may need playtest tuning — no translate carried).
`combo/ComboShip.cpp` — consolidated spoiler `oot`/`mm` placement arrays show real foreign names
(apply payloads keep the sentinel).

**Playtest-pending:** MM songs cross-game render (env-color path looks correct statically); owl-statue
held-up position; foreign item landing on a starting check (Link's Pocket etc.) delivering at
save-init.

## Ending gated on both final bosses defeated (2026-07-07)

**Why:** OOT and MM each fired their own credits the instant their final boss died — but only one game
ticks at a time, so beating Ganon played OOT's full ending while Majora was still alive (and vice
versa). Now the ending plays only after BOTH are dead: the first kill plays its death cutscene then
warps the player back to the cross-game portal to finish the other game; the second kill lets that
game's native ending run as the finale.

**Combo-owned (`combo/ComboShip.cpp`, no merge risk):** `Combo_OnFinalBossDefeated(game, fileNum)`
records each kill in a per-slot sidecar (`Randomizer/save{N}-ComboCompletion.json`, `{oot,mm}` bools),
returns 1 iff both are dead. Loaded on OOT save-load (`Combo_OnOOTSaveLoad`) so it survives
quit/resume and MM's Song-of-Time cycles. Registered into both DLLs via the new setters below.

**Port seams (`COMBO_BUILD`-guarded — preserve on merges):**
- `soh/soh/OTRGlobals.cpp` — `gComboFinalBossDefeated` pointer + `SOH_SetFinalBossDefeatedCb` export.
- `mm/2s2h/BenPort.cpp` — `gComboFinalBossDefeated` pointer + `MM_SetFinalBossDefeatedCb` export.

**Vendored boss seams (`COMBO_BUILD`-guarded — preserve on merges, ~13 lines each):**
- `soh/src/overlays/actors/ovl_Boss_Ganon2/z_boss_ganon2.c` — death cutscene `case 20`: if not both
  dead, warp to `ENTR_TEMPLE_OF_TIME_WARP_PAD` (adult, no cutscene) instead of the Chamber of the
  Sages credits. The pedestal is the guaranteed route to Child (the Master Sword is in hand after
  Ganon) and from there to the Mask Shop portal.
- `mm/src/overlays/actors/ovl_Boss_07/z_boss_07.c` — Majora's Wrath death: if not both dead, warp to
  `ENTRANCE(SOUTH_CLOCK_TOWN, 0)` (no cutscene) instead of the Termina Field `0xFFF7` credits.

**Revised (2026-08-13, issue #137):** the first-kill warp originally targeted
`ENTR_MARKET_DAY_OUTSIDE_HAPPY_MASK_SHOP` with `linkAgeOnLoad = 0` — but 0 is `LINK_AGE_ADULT`, so
Link stayed adult and the adult scene layer (+2) landed him in Market Ruins with the Mask Shop
boarded up. Now warps to the Temple of Time adult spawn instead of forcing child: the player must
travel to Child via the pedestal anyway to reach the portal.

**Playtest-pending:** both orders (Ganon-first and Majora-first); portal reachable after each warp;
resume-after-first-kill keeps the flag; finale plays on the second kill.

## Headless rando playthrough validator (`comborando --playthrough`)

`comborando` (own `EXCLUDE_FROM_ALL` target) forward-simulates a finished cross-world seed to judge
beatability with an exact item-by-item sphere trace, so a seed's completability (and, when stuck, the
exact reason) can be verified headless. Traversal lives in `combo/rando/ComboPlaythrough.h`
(`ComboRando::RunPlaythrough`, shared with the in-game generator).

**Port seams (`COMBO_BUILD`-guarded — preserve on merges):**
- `soh/soh/Enhancements/Lang/Lang.cpp` — `Lang::Translate` returns the raw key (cached; it returns a
  reference now) and `TryTranslate` reports not-initialized instead of asserting when language data isn't loaded, **gated on `gComboHeadlessRando`** (set only by `SOH_InitRandoHeadless`,
  never the game). Lets the headless option/trick tables build without the ResourceManager/assets. In-game
  the flag is false → the assert is unchanged (byte-identical behavior).
- `soh/soh/OTRGlobals.cpp` — `gComboHeadlessRando` flag + `Rando::Settings::CreateOptions()` in
  `SOH_InitRandoHeadless` (wires RSK CVar names so a spoiler's settings reach the Context headless).

**Tricks honored by fill + oracle (`soh/soh/OTRGlobals.cpp`):** the player's enabled tricks live in the
`EnabledTricks` CVar (CSV of stable NameTags, written by the rando menu); nothing pushed them into the
Context, so `SetAllToContext` left every trick off — the cross-world **fill** and the reachability oracle
both ran trick-less. `Combo_ApplyEnabledTricks()` now applies that CVar to `ctx->GetTrickOption` after every
`SetAllToContext` (in `SOH_PrepRandoContext` + `EnsureOracleInit`), so a seed generated with tricks enabled
is generated *and* validated with them. Exports `SOH_DumpEnabledTricks` / `SOH_SetEnabledTricks` /
`SOH_SetAllTricks` drive it for the validator; the consolidated spoiler carries `oot.enabledTricks`.
NOTE: this changes generation — seeds made with tricks on become trick-dependent (intended).

**Combo-owned oracle fix (MM dump):**
- `mm/2s2h/BenPort.cpp` `MM_DumpRandoStaticData` — when boss remains aren't shuffled, `GeneratePools`
  drops `RCTYPE_REMAINS` checks, so the four Remains never reach the oracle even though Moon/Majora access
  gates on `RemainsCount()`. Emit each non-shuffled Remains as a `fixed` placement of its vanilla item
  (credited when its boss-warp check is reachable). Mirrors the OOT vanilla-shop Deku Shield fix.

**Follow-ups (not done):** the in-game apply of the new Remains fixed-placements isn't playtested
(comborando doesn't apply placements); the port-touching seams aren't runtime-verified in-game; naming the
exact trick that unblocks Pass 2 (vs. the blocking location) would need bisection.

## MM save init: sariaPriorityItems required by upstream Saria's-Song hint (2026-07-14)

The 2026-07-13 upstream merge added the Saria's-Song-hint feature; `Rando::Spoiler::ApplyToSaveContext`
now hard-reads `spoiler["sariaPriorityItems"]` (SariasSongHint.cpp). ComboShip's `MM_InitRandoSaveFile`
(`mm/2s2h/BenPort.cpp`) builds a synthetic spoiler that lacked the key → `type_error.302` → every combo
rando save fell back to a vanilla MM save. Fixed by supplying an empty array (combo seeds carry no MM
hint priorities; cross-game hints are a future feature).

## MM rando save-init strips + combo-return fixes (2026-07-14)

**Why:** Combo MM rando saves started with the vanilla Kokiri Sword / Hero's Shield and the combo
baseline's force-granted Magic — `MM_InitRandoSaveFile` mirrored native `OnFileCreate` but missed
its "Remove Sword & Shield" step, and never cleared the baseline's `isMagicAcquired`. Separately,
the MM→OOT return crashed (UAF in `DungeonInfo::IsVanilla`) and the moon crash kicked the player
back to OOT instead of restarting the MM cycle.

**Vendored (`COMBO_BUILD`-guarded):**
- `mm/2s2h/BenPort.cpp` — `MM_InitRandoSaveFile` strips sword/shield equip values and
  `isMagicAcquired` alongside the existing Ocarina/Deku-Mask/songs strip; the MM→OOT portal
  trigger now requires `spawnNum == 1` (the South Clock Town door) so cycle resets (moon crash /
  Song of Time respawn at spawns 0/2/3/6 in `SCENE_INSIDETOWER`) stay in MM.
- `soh/src/code/title_setup.c` — the combo-return jump fires `GameInteractor_ExecuteOnLoadGame`
  after `Sram_OpenSave` like `FileChoose_LoadGame` does; `Save_LoadFile` recreates `gRandoContext`,
  and without the hook the check tracker's region-table `ctx` dangled → UAF on the next recalc.

## Cross-game hints (closes GAP-2/GAP-3, 4 phases, 2026-07-14/15)

**Why:** native `CreateAllHints`/`CreateWarpSongTexts`/`PareDownPlaythrough` never ran for combo
seeds (GAP-3's interim was forcing hint settings off, vanilla NPC text). This feature runs a
combo-owned equivalent (`combo/rando/CrossHints.h::Generate`, Phase 3) after the pare-down
(`ComboPlaythrough.h`, Phase 3) and wires both games to *display* its pre-rendered output — no
runtime lookups on either game's side, since only the combo layer sees both worlds.

**Phase 1 (bug fixes preceding the feature):**
- `mm/2s2h/Rando/Rando.cpp`/`.h` — new `GetItemLocationHintName(randoItemId, exact)`: resolves a
  hint's location whether the item lives in an MM check or was cross-placed into OOT (family-B),
  replacing ad hoc `FindItemPlacement` + `GetLocationNameForHint` call pairs at 6 call sites
  (`DmStk.cpp`, `EnKgy.cpp`×2, `EnTimeTag.cpp`, `EnTalk.cpp`×2, `EnZow.cpp`) that broke for
  cross-placed items (no `RandoCheckId` to find).
- `mm/2s2h/BenPort.cpp` — dump additions feeding `GetItemLocationHintName`'s and CrossHints's data
  needs (locationHints/weightClass — see Phase 2).
- `soh/soh/OTRGlobals.cpp` — hint dump + apply-time hookup for the combo hint layer.

**Phase 2 (schema/data exports):**
- `soh/soh/Enhancements/randomizer/3drando/hints.cpp`/`.hpp` — `GetAlwaysHintCandidates()` (resolved
  always-hint check list) and per-piece `CreateChildAltarHint()`/`CreateAdultAltarHint()` exposed
  (combo owns hint distribution separately from `CreateStaticHints()`'s bundle).
- `soh/soh/Enhancements/randomizer/Messages/StaticHints.cpp` — skulltula reward + 100-skulls hint
  text now check `RG_COMBO_FOREIGN` and substitute the real cross-placed item's display name via
  `OOT_LookupForeign` (previously showed the sentinel's own placeholder hint).
- `soh/soh/OTRGlobals.cpp` — `SOH_DumpRandoHintData` (checks/items/hintTextTable/requiredTrials
  schema `CrossHints.h` consumes).

**Phase 3 (generation + OOT injection):**
- `combo/rando/CrossHints.h` (new) — `ComboRando::Generate`: seeded (`masterSeed ^ 0x48494E54`)
  weighted hint distribution mirroring `hintSettingTable`, drawing candidates from both games'
  dumps with no world bias; outputs `{oot: [...], mm: {gossipPool, itemLocations}, stats}`.
  Superseded the ComboMenu-owned sphere-hint panel (removed from `combo/gui/ComboMenu.cpp`/`.h`).
- `combo/rando/ComboPlaythrough.h` — `RequirednessResult`/pare-down parsing feeding WotH/Foolish
  hint categories (closes GAP-2).
- `combo/ComboShip.cpp` — `SOH_ApplyComboHints` call after OOT placement apply (generate + reload
  paths).
- `soh/soh/OTRGlobals.cpp` — `SOH_ApplyComboHints` applies the consolidated `hints.oot[]` array as
  real `Rando::Hint` MESSAGE-type entries (gossip stones, trials, Ganondorf).
- `soh/soh/SaveManager.cpp` — combo MESSAGE hints round-trip all 3 languages (`comboMessagesEn/De/Fr`)
  since the native per-hint save schema is current-language-only.

**Phase 4 (MM gossip stones + Family-B upgrade + docs, this phase):**
- `mm/2s2h/Rando/ActorBehavior/EnGs.cpp` — `GetRandomCheck` folds `hints.mm.gossipPool` entries
  (loaded lazily per save-slot, cached like `MM_LookupForeign`) into the SAME weighted draw via the
  existing `100 + (w-1)*strength` formula — one RNG source, no bias. A cross entry has no
  `RandoCheckId`; it's returned via a new `outForeignText` out-param the caller displays directly,
  short-circuiting the native item/location lookup. Excluded from the purchasable-repeat pool
  (`repeatableOnlyObtained`) since MM can't see OOT's obtained-state.
- `mm/2s2h/Rando/Rando.cpp` — `GetItemLocationHintName`'s family-B path tries `hints.mm.itemLocations`
  (Phase-3 region-rendered text) first, falling back to Phase 1's raw check-name string for seeds
  generated before the hints object existed.
- `combo/rando/CrossForeign.h` — `MmHints`/`LoadHintsMM(slot)`: per-slot lazy loader for the
  consolidated file's `hints.mm` object, mirroring `LoadForeignForGame`'s never-throws contract.

**Code-review fixes (2026-07-15):**
- `soh/soh/OTRGlobals.cpp` — `SOH_DumpRandoHintData`'s `dump()` moved inside the try + uses
  `error_handler_t::replace`, so malformed UTF-8 in authored hint text can no longer throw
  `type_error.316` across the extern "C" boundary.
- `combo/rando/CrossHints.h` — native "Always"-hint checks (Big Poes, Mask Shop, frogs, skull-reward
  counts, etc) are now actually distributed: `Preset` gained `alwaysCopies` (mirroring
  `hintSettingTable`'s 0/1/2/2), and `Generate` places one hint per exported `alwaysHintChecks` entry
  (× copies) before the weighted loop, using the same location+item composition as the other
  categories. Previously these were exported but never consumed, so native always-hints never landed
  on a gossip stone.

**Known v1 limitations (documented, not bugs):** trial/gossip text for cross entries is English-only
(no translation source); MM can't exclude an already-obtained OOT item from its own gossip pool
(only its own-game repeat-hint pool is protected). ~~Ganondorf's combined-hint phrasing variant isn't
mirrored~~ — fixed 2026-08-29, see below.

## Ganondorf hint variants + foreign item names in hints (2026-08-29)

**Why:** a player's Ganondorf hint showed an EMPTY textbox. `BuildGanondorfHint` (StaticHints.cpp)
picks the message by INDEX from live state — 1 or 2 while Master Sword is shuffled and unowned — but
the combo payload carried a single message, and `Hint::GetHintMessage` returns empty text for an
out-of-range index. The seed had Master Sword shuffled, so the player could never see a hint.

- `combo/rando/CrossHints.h` — new `itemAreaText` resolver (an OOT item's area wherever it landed, in
  either game), shared with the altar block's `rewardArea`. The Ganondorf hint now emits all three
  variants in native's `hintKeys` order (LA_ONLY / MS_ONLY / LA_AND_MS) when the sword is shuffled and
  isn't a starting item. `nullopt` (item in no check at all — starting item, or category not shuffled)
  means the hint is not emitted, so native fills that slot from its own placement instead: a static
  hint never names a location for an item that isn't in the pool.
- `soh/soh/OTRGlobals.cpp` — `SOH_DumpRandoHintData` exports `shuffleMasterSword`/`startingMasterSword`;
  `Combo_IsUsedHintTemplate` allows the two extra Ganondorf templates plus `RHT_YOUR_POCKET`.
- `soh/soh/Enhancements/randomizer/hint.cpp` — `GetHintMessage` falls back to the LAST message when a
  builder indexes past a MESSAGE hint's payload, so an old seed (or any short payload) shows the one
  variant it has instead of a blank box. It has to sit here, not in the apply walk: `LoadRandomizer`
  rebuilds every hint from the save's own `comboMessagesEn` array AFTER `SOH_ApplyComboHints` runs, so
  anything the walk padded is thrown away on a save load.
- `soh/soh/Enhancements/randomizer/hint.cpp` — `GetItemHintText` resolves `RG_COMBO_FOREIGN` through
  the foreign map. The sentinel's own hint key is `RHT_NONE`, which renders as the literal string
  "No Hint", so every item-naming hint pointing at a cross-placed check used to say "I will give you
  No Hint!" (Loach, HBA, Malon, Big Poes, Chickens, Biggoron, Frogs, OoT, Mask Shop). A lookup that
  races the blob push falls back to "something", never to the sentinel.
- `soh/soh/Enhancements/randomizer/hook_handlers.{h,cpp}` — `OOT_LookupForeignByCheck`, the same
  lookup keyed by check for callers with no save/location context.
- `combo/gui/ComboHintTracker.cpp` — shows a multi-message hint's last (most complete) variant.

Verified headlessly: regenerating the reported seed changes only the Ganondorf entry (1 -> 3 messages,
message 0 byte-identical); all 42 other OOT hints, the MM hints and both placement maps are unchanged,
because the new templates have no clarity variants and so draw nothing from the RNG.

**Known limitations (unchanged):** composed area names are English in all three languages, including
for OOT areas that do have translations (`areaText` wraps them in `EnglishOnly`); warp-song hints still
use native's OOT-only area resolution; ~~the 12 area-type NPC static hints (Sheik, boss keys, Dampé,
Greg, Saria, Mido, Fishing Pole) still say "an Isolated Place" for a cross-placed target~~ — fixed
2026-09-02, see "NPC item hints resolve cross-placed items" below.

**Settings-persistence fix (2026-07-16):** the silent file-select auto-reload
(`Combo_OnReloadRequest(NULL)`) was writing the pending seed's `gRando.*` CVars over the user's
configured settings, which then leaked into `ship2ship.json`. Fix, all in `combo/ComboShip.cpp`:
- OOT: snapshot the user's settings (`SOH_DumpRandoSettings`) before the seed's are restored for
  reproduction, then restore the snapshot right after `SOH_ApplyRandoPlacements`/hints — OOT only
  reads settings CVars at that prep step, never again during play.
- MM: `MM_RestoreRandoSettings(mmSettings)` no longer runs at reload time. The seed's MM settings are
  stashed (`g_PendingMMSettingsJson`) and applied in `Combo_OnOOTSaveInit`, immediately before
  `MM_InitRandoSaveFile` (the only place MM reads them), then the user's snapshot
  (`g_UserMMSettingsSnapshot`) is restored right after.
- An explicit dropped-file load (non-null path) is a deliberate seed switch: its settings are left in
  place instead of being restored back (`g_ComboReloadRestoreUserMM`).

**Settings-persistence review follow-up (2026-07-16):** `Combo_FinalizeGenerate` (a fresh in-game
generate, not a reload) now clears `g_PendingMMSettingsJson`/`g_UserMMSettingsSnapshot`/
`g_ComboReloadRestoreUserMM` — a stale pending-seed's MM settings were otherwise left to apply at the
next slot-bind over the freshly generated seed's placements. An explicit drop also applies its MM
settings to CVars immediately (not just at slot-bind), matching OOT's immediate baseline switch, so
quit-before-Start can't persist a mixed OOT=seed/MM=old-user `ship2ship.json`.

Known limitation (not fixed — see `randomizer_check_objects.cpp` `UpdateImGuiVisibility`, called from
`SohMenuRandomizer.cpp`): it reads ~67 `CVAR_RANDOMIZER_SETTING(...)` CVars directly rather than
`gRandoContext->GetOption()`. During a combo session the OOT Randomizer settings menu shows (and this
function reacts to) the user's live config, not the loaded seed's — opening that menu mid-session can
compute check-tracker visibility against the wrong option set. Rewriting ~67 vendored reads to go
through the rando context was judged too large/risky for this fix; left as a documented gap.

## Cross-hint playtest fixes: color, dump size, altar (2026-07-16)

**Why:** playtest of the cross-hints feature found 3 issues: hint text displayed with no color,
Debug seed-gen was slow due to a ~2MB hint-schema JSON dump per fill, and the altar hint showed a
literal `[[3]]`/`[[N]]` for any dungeon reward cross-placed into MM.

**Fix 1 (color lost):** `soh/soh/OTRGlobals.cpp`'s `Combo_CustomMessageToJson` exported hint text with
`MF_RAW`, which never runs `EncodeColors` — the native `colors` vector (never itself serialized) was
silently dropped, so the reconstructed `CustomMessage` on the combo side had no colors and rendered
plain. Switched to `MF_ENCODE`, which bakes colors into `%g`/`%w`-style escapes while the vector is
still attached and leaves `[[N]]`/`&`/`^`/`|sing|plur|` untouched, so combo's substitution and the
existing display path are unaffected.

**Fix 2 (perf, partial — safe wins only, per explicit scope):**
- `soh/soh/OTRGlobals.cpp`'s `SOH_DumpRandoHintData`: `hintTextTable` trimmed from all ~1646 `RHT_*`
  entries to `Combo_IsUsedHintTemplate`'s allowlist (the WotH/Foolish/CanBeFoundAt/Hoards/Ganondorf/
  junk/altar + option-driven end-clause templates `CrossHints.h` can actually emit). Checks/items
  dumps were NOT trimmed: an attempt to filter them to the seed's placed set (`checks[]`/`items[]`
  restricted via a caller-supplied filter) caused a reproducible crash in headless verification and
  was reverted — flagged as a follow-up, not shipped. Net effect: ~2.05MB -> ~1.53MB dump (seed 1).
- `combo/ComboShip.cpp`: `buildOotCheckAreas(sohHintDump)` was re-parsed twice (once for the pare-down
  call, once for the foreign-array enrichment after the fill loop) — now parsed once into
  `ootCheckAreasCache` and reused. `Combo_FinalizeGenerate`'s `ComboHintsPresentInJson`/
  `ComboHintsJsonFrom` both re-parsed the whole consolidated spoiler just to check/extract the
  `hints` field — merged into one `ComboHintsJsonFrom` that returns the parsed sub-object directly.
- `combo/rando/CrossHints.h`'s `NeedsRequirednessPareDown`: also skips the pare-down when
  `hintDistribution` is 0 ("Useless" preset — no WotH/Foolish category at all), not just when gossip
  stones are off; conservative for every other distribution (WotH/Foolish always nonzero there).

**Fix 3 (altar `[[N]]` literal):** native `CreateChildAltarHint`/`CreateAdultAltarHint`
(`3drando/hints.cpp`) resolve reward locations via `FindItemsAndMarkHinted`, which only searches
`ctx->allLocations` (OOT's own checks) — a reward cross-placed into MM comes back `RC_UNKNOWN_CHECK`
and is skipped, leaving `InsertNames` with fewer areas than template slots.
- `soh/soh/OTRGlobals.cpp`: `SOH_ApplyRandoPlacements` now skips its own
  `CreateChildAltarHint()`/`CreateAdultAltarHint()` calls when `sComboHintsPresent` (combo supplies
  the altar hint instead, via `SOH_ApplyComboHints`'s new `"__ALTAR_CHILD__"`/`"__ALTAR_ADULT__"`
  sentinels -> `RH_ALTAR_CHILD`/`RH_ALTAR_ADULT`, added as `HINT_TYPE_MESSAGE`); `CreateStaticHints()`
  (called at the end of `SOH_ApplyComboHints`) self-skips the already-enabled key, so native never
  overwrites combo's version. Back-compat (no combo hints payload) is unaffected — those two calls
  still run as before.
  `SOH_DumpRandoHintData`'s options now also resolve the exact end-clause template key + count for
  each option family (bridge/Ganon's-boss-key/Ganon's-soul/win-condition + door-of-time), mirroring
  `hint.cpp`'s `GetBridgeReqsText`/`GetGanonBossKeyText`/`GetGanonsSoulText`/`GetWinconText`/altar
  door-of-time branch exactly (same `Is()` checks) — the combo side gets a template NAME + count, not
  an enum ordinal to reinterpret, so there's no ordinal-drift risk if the enums change.
- `combo/rando/CrossHints.h`: composes both altar hints from `RHT_CHILD_ALTAR_STONES`/
  `RHT_ADULT_ALTAR_MEDALLIONS`, resolving each reward (`Kokiri's Emerald`/`Goron's Ruby`/
  `Zora's Sapphire`/5 medallions + Light Medallion) by scanning the FULL placement list (not the
  advancement-filtered candidate list — a reward's advancement stamp isn't guaranteed reliable) for
  an OOT-owned item of that name, then resolving its check's area via `ootChecks`/`mmLocationHints`
  regardless of which game holds the check. Appends the resolved end clauses (door-of-time for child;
  bridge+GBK+soul+wincon+text-end for adult), replicating `InsertNumber`'s `|singular|plural|`+`[[d]]`
  substitution. Only emitted when `totAltarHint` is on (matches native gating; off leaves the earlier
  "No Hint" fix's behavior untouched).
  **Known residual gap:** one dungeon-reward item occasionally isn't found in the placement list at
  all for a given seed (pre-existing fill/dump completeness gap, not something introduced by this
  composition) — degrades to "an unknown place" for that one slot rather than crashing or leaving a
  literal `[[N]]`; needs its own investigation, out of scope here.

**Verified:** all 4 targets (soh/2ship/ComboShip/comborando) build clean; headless
`comborando.exe --seed <n>` run repeatedly (multiple seeds, 3x each) with no crash; same seed run
twice produces byte-identical `hints` and placements (determinism preserved); consolidated spoiler's
`hints.oot[]` altar entries contain `%`-color codes and every `[[N]]` slot filled (no literal
placeholder) except the one known residual gap above.

## Native barren predicate: major-item signal (2026-07-16)

**Why:** Native (`fill.cpp CalculateBarren`) marks a region barren iff it has NO WotH item AND
NO major item (`Item::IsMajorItem`, `item.cpp`). ComboShip's cross-hint rollup had only a WotH
signal (`areaHasRequired`), so it over-marked barren: a region holding a major-but-not-required
item (e.g. a second progressive copy) was wrongly foolish.

**`soh/soh/OTRGlobals.cpp` (`SOH_DumpRandoStaticData`, COMBO_BUILD pool/fixed):** each `pool[]`
and `fixed[]` entry now also emits `"major": RetrieveItem(rg).IsMajorItem()` beside `advancement`.
`IsMajorItem` reads the live Context options, same as `IsAdvancement`, so it's valid during the dump.

**MM:** no `IsMajorItem` equivalent; `MM_DumpRandoStaticData` is unchanged and emits no `major`
flag. `ParseSpoilerPlacements` falls back to `major = advancement` when the flag is absent, so MM
placements treat every advancement item as major (conservative — never over-marks barren).

**`combo/rando/ComboPlaythrough.h`:** `CwPlacedItem` gains `major`; `ParseSpoilerPlacements` loads
`majorByName` from the dump (fallback to advancement) and stamps each placement.
**`combo/rando/CrossHints.h`:** a region enters the foolish pool only if it has no WotH item AND
no major item (`areaHasMajor`). Deliberately produces fewer barren regions than before (native parity).

**If future upstream touches `Item::IsMajorItem`:** re-check the dump flag and the barren derivation.

## OOT hearts as junk in the combo fill (2026-07-17)

**Why:** MM already dumps hearts as non-advancement (`BenPort.cpp` `isAdvancement` skips
`RITYPE_HEALTH`). OOT's `IsAdvancement()` marks Piece of Heart / Heart Container / Treasure-Game
Heart as advancement, bloating the OOT advancement pool the cross-fill must place reachably. Hearts
are never logic-required under glitchless, so treating them as junk shrinks dead-ends. Only caveat:
high `RSK_DAMAGE_MULTIPLIER` (8x/16x) — conservative, matches MM, never a softlock.

**`soh/soh/OTRGlobals.cpp` (`SOH_DumpRandoStaticData`):** a local `comboIsAdv(rg)` returns false for
`RG_PIECE_OF_HEART`/`RG_HEART_CONTAINER`/`RG_TREASURE_GAME_HEART`, else `IsAdvancement()`. Used at
every advancement emit site (pool, fixed, fallback, items). `item_list.cpp`/`IsAdvancement()` is NOT
touched, so native single-game SoH is unchanged.

## Honor OOT logic/accessibility settings in the combo fill (2026-07-17)

**Why:** The cross-fill ignored OOT's `RSK_LOGIC_RULES` and `RSK_ALL_LOCATIONS_REACHABLE` — it always
ran an all-reachable assumed fill. Native OOT relaxes: No Logic fast-fills everything; ALR-off places
with logic only until beatable. The combo fill now honors these **per-game**: OOT relaxes, MM always
stays all-reachable (MM reachability must never degrade).

**`soh/soh/OTRGlobals.cpp` (`SOH_DumpRandoStaticData`):** the dump gains an `"accessibility"` block
(`noLogic`, `allLocationsReachable`, `lockOverworldDoors`) read from the live
Context. Defaults (ALL_REACHABLE) if the prep throws.

**`combo/rando/CrossWorldRando.h`:** `enum class OotAccess { ALL_REACHABLE, BEATABLE_ONLY, NO_LOGIC }`
+ `OotAccessFromDump` (No Logic wins; else ALR-off => BEATABLE_ONLY). `CrossWorldCombinedFill` takes a
defaulted `OotAccess` param. Per mode:
- **ALL_REACHABLE:** unchanged; `toPlace = advItems` unreordered so a fixed seed is bit-identical.
- **NO_LOGIC:** assumed-fill only MM advancement; OOT advancement rides the junk fast-fill.
- **BEATABLE_ONLY:** assumed-fill the full set, but a single dead-ended OOT item is stranded to the
  junk fast-fill (MM dead-ends still retry the pass).
Validation classifies unreachable advancement by **item-game**: MM unreachable is always fatal/retry;
OOT unreachable is fatal only under ALL_REACHABLE, tolerated (logged) under relaxed modes. BEATABLE_ONLY
additionally requires the win still holds (`reachableFixpoint` now also returns the final `ootOwned`).

See "Gate MM on the OOT→MM portal region" below — the portal is no longer ungated, which is what makes
the MM-always-all-reachable rule above sound.

**`combo/rando/ComboPlaythrough.h`:** `MmOnlyMajoraGoal` — under NO_LOGIC the pare-down (WotH) gates
requiredness on MM only, since OOT may be structurally unbeatable from empty. Wired at both
`PareDownPlaythrough` call sites (`ComboShip.cpp`, `ComboRandoHeadless.cpp`).

**`combo/ComboRandoHeadless.cpp` (`--playthrough` verdict):** a No Logic seed that is OOT/Ganon
unbeatable but keeps MM fully reachable + Majora beatable is downgraded from FAIL to PASS (No Logic).

**Hearts:** see the preceding "OOT hearts as junk" section — shrinks the OOT advancement pool.

## Cross-game foreign-draw hardening: cache liveness, colour pinning, recipe validation (2026-07-26)

Review follow-ups on the foreign-item draw path (`combo/menu/ComboForeignDraw{OOT,MM}.h`,
`ComboItemDraw{ABI,OOT,MM}.h`, `ComboForeignAnim.h`, both `z_draw.c` exposures).

**1. Transient vs permanent resolution failures.** The per-check draw cache used to write a sticky
`ok=false` entry on *every* failure path, so a lookup that merely ran too early froze the sentinel
into that check for the whole save slot — and worst on `stateDependent` recipes, which re-resolve
every frame and therefore get thousands of chances to hit a transient failure. Two changes:
- The fill is now a separate function returning `Ok / Unknown / NotReady`, and the recipe is built
  into a **local** that is only copied into the cache after the attempt — a failure can never clobber
  a live cached recipe (this also fixed the animated branch silently dropping `stateDependent`).
  `NotReady` erases the entry and retries next frame; only `Unknown` negative-caches (that path is
  what keeps junk checks from making a cross-DLL call every frame).
- Producers can now say "not ready" over the ABI: `CW_DRAW_NOT_READY (-1)`. `OOT_GetItemDrawInfo`
  returns it while `OTRGlobals::Instance` / `gRandomizer` / `gRandoContext` are null (normal while OOT
  is dormant) instead of the old `0`.
- Both draw caches are additionally keyed on the foreign-map **generation** — MM already had
  `Rando::MiscBehavior::ComboRandoGen()`; OOT gained `OOT_ForeignMapGen()`, bumped by
  `SOH_LoadComboRando` and by the lazy rebuild inside `OOT_LookupForeign`. A negative entry recorded
  before the spoiler blob arrived is therefore discarded when the map is (re)built, without paying a
  per-frame retry for seeds that genuinely have no foreign checks.

**2. Colour pinning on every handler.** MM's scene `AnimatedMaterial` type-4 entries leave a
continuously-interpolated prim colour in the pipeline; a foreign recipe that only sets env inherits
it (playtest bug: an OOT key ring cycling colours in MM). The pin existed on two handlers only. It is
now a macro per consumer (`MM_FOREIGN_PIN_{OPA,XLU}` / `OOT_FOREIGN_PIN_{OPA,XLU}`) emitted
immediately after *every* `Gfx_SetupDL25_*` / `Gfx_SetupDL_25*` and before the handler's own colour
commands, including both streams of the ops interpreter (`CW_OP_SETUP_OPA` / `CW_OP_SETUP_XLU` each
re-pin, so an ops recipe opening on XLU — MM's `DrawDoubleDefense` — is covered).
`MM_DrawForeignMusicNote` is the one exception to "pin the setup's stream": its OOT original sets up
*Opa* state but submits on XLU, so the XLU pin is used.

**3/4. Recipe validation.** soh's `z_draw.c` mirror of `CwDrawKind` now carries explicit `= N` values
(MM's already did), so inserting a kind can't silently re-tag every OOT recipe. And
`CwMinDlistsForKind()` (in the ABI header) gives the lowest `dlists[]` slot each kind's handler
blind-indexes; both resolvers reject a shorter recipe as `Unknown` before caching it, so a handler
can never `gSPDisplayList(disp, NULL)`. `CW_DRAW_KIND_OPS` is exempt — the interpreter already
bounds-checks each `CW_OP_DLIST` index.

**5/6. Misc.** The OOT-host animated branch now copies `anim.stateDependent` (the MM mirror always
did). All four `*_GetItem{,Anim}DrawInfo` exports wrap their **entire** body in `try/catch(...)`:
`itemNameToEnum.find` / `GetItemIdFromDisplayName` construct `std::string`s and `CVarGetInteger`
runs before the fill, and an unwind across the C ABI into the other DLL is unrecoverable.

**Detail moved out of inline comments** (project rule: 1-2 line inline comments):
- *Draw bytecode (`CwDrawOp`)*: for funcs shaped as per-DL transforms/colours rather than one flat
  OPA/XLU submission (MM's `DrawClock`, `DrawOwlStatue`, `DrawTycoonWallet`). The producer folds its
  own live values into the ops; the consumer replays them against its own matrix stack and gbi.
  Anything needing GPU state beyond this (texture scrolls, skeletons) gets a dedicated `CwDrawKind`.
- *`matAnimPath`*: generalizes `xluSeg8TexScroll` for items whose animation lives in a
  `TextureAnimation` resource (MM's Moon's Tear). The consumer loads it from the owning game's RM
  (`ComboForeignTexAnim_Run`) and binds the animated segment before the DLs; the path is the owning
  game's own unrouted `"__OTR__..."` string. The skulltula token has *no* such resource — MM draws it
  with an inline `Gfx_TwoTexScrollEx` — hence the separate hardcoded flag.
- *Handler invariant (`ComboForeignDraw{MM,OOT}.h`)*: every DL that samples a segment is preceded by
  a bind of that segment **in the same stream**, so we never submit a DL against an unbound segment
  (the documented garbage-DL crash class). Scroll/matrix params are constant per func and taken
  verbatim from the owning game's source; only per-instance colours travel as data.
- *No namespace in `ComboForeignAnim.h`*: `OPEN_DISPS`/`CLOSE_DISPS` embed block-scope declarations of
  `FrameInterpolation_Record*Child`. A prior visible `extern "C"` declaration gives the block-scope
  redeclaration C linkage — but only at global scope; inside a namespace MSVC mangles it as C++ and
  the link fails (verified). Hence the `extern "C"` pre-declaration and `Cfa-`/`ComboForeignAnim_`
  name prefixes instead of a namespace.
- *Limb-DL routing*: limb DLs in a foreign loaded skeleton are `"__OTR__<path>"` string pointers
  (`SkeletonLimbFactory` stores `path.c_str()`). The host's GbiWrap resolves plain `"__OTR__"` strings
  at submission time against the *host's* RM (wrong game); `"__OTR__@<game>:"` strings instead go out
  as `G_DL_OTR_FILEPATH` commands the interpreter resolves against the named game's RM with scoped
  inner-reference resolution. `CfaRouteLimbDList` rewrites and interns them (the pointer is emitted
  into the display list and dereferenced later, so it must outlive the frame).
- *Texanim segment hygiene*: OOT re-establishes segments 8-D at the start of each frame's buffers
  (`Scene_Draw` -> scene draw config, `z_scene_table.c sDefaultDisplayList`), so contamination is
  bounded to commands *after* the draw in the current stream; re-pointing at an empty DL makes those
  see a no-op instead of our prim/env-colour DL.
- *MM `GetItem_GetDrawTableEntry` portability*: only self-contained funcs (plain
  `Gfx_SetupDL25 Opa/Xlu` + optional scale) are exposed as `KIND_SIMPLE`. Funcs needing extra MM
  runtime state that *can* be replayed get a `CwDrawKind` and the raw table row; the rest return 0 and
  the other game falls back to its sentinel. Remains ARE portable (their object-segment setup is
  vestigial under OTR extraction) — only the 0.02 scale must carry across.

## Foreign draws for the soh 9.3.0 rando items (2026-10-09)

soh 9.3.0 added four bespoke draw funcs (silver rupees, Scarecrow's Song, nut bag, stick bag) with no
row in `OOT_DescribeCustomDraw`, so MM drew their gid fallback (small key, white note, plain nut/stick).
`combo/menu/ComboItemDrawOOT.h` now describes all four; MM consumes them in `ComboForeignDrawMM.h`.

- **Progressive tiers:** the effective RG is now the resolved tier (`actual` from `GetGIEntry`), not
  only `drawItemId` of rando-table entries. Nut/stick capacity tiers are vanilla-table, so the old rule
  missed their bag draw. This mirrors native, which draws with the resolved tier's own draw func.
- **Nut bag** reuses `CW_DRAW_KIND_DEKU_NUTS` with `setupDlOpa` = 26 Opa; `MM_DrawForeignDekuNuts` now
  honours it (null for vanilla nuts, so they are unchanged).
- **Silver rupee, NewDrops on:** `COLOR_LAYERS` inner/outer rupee. `CwLayerPrim` emits lodFrac 0 where
  native uses 0x80; accepted.
- **Silver rupee, NewDrops off:** new `CW_DRAW_KIND_SILVER_RUPEE` plus an appended ABI field
  `segTexPath` (OOT's own unrouted texture path). It cannot go in `dlists[]` because the resolver
  routes every entry. `gRupeeSilverTex` exists in both archives, so seg 8 is bound under OOT's RM
  (same rule as `CfaBindSeg`, see resource-mgmt.md). Grayscale cosmetic travels in `primColorOpa`
  (alpha 0 = off). Both silver branches are `stateDependent` (CVars can flip mid-session).
- **Fallback warning:** an item with a custom draw func but no row logs one `SPDLOG_WARN` per RG, so
  the next upstream draw func shows up in the log instead of silently drawing the wrong model.

## Gate MM on the OOT→MM portal region (2026-07-26)

**Why:** the cross-fill never modeled the portal — every call site passed `portalCheckName=""`, so
`portalOpen` was unconditionally true and MM was reachable from sphere 0. The fixpoint then credited an
OOT item placed on an MM check back into `ootOwned` and re-queried OOT with it, "proving" the portal
reachable using an item obtainable only through the portal. Real softlocks (adult start, Door of Time
behind Song of Time, Song of Time behind the portal). `portalCheckName` can never work: `RR_MARKET_MASK_SHOP`
holds no real checks (`RC_MASK_SHOP_HINT` is an `OtherHint`, `RC_MK_MASK_SHOP_SIGN` a sign), and the
oracle only returns `allLocations` names. The portal must be modeled as **region** access.

**`soh/soh/OTRGlobals.cpp`:** `Combo_SOH_Rando_GetReachableChecks` stashes
`RegionTable(RR_MARKET_MASK_SHOP)->Child() || ->Adult()` into a file-static at the end of its existing
`ReachabilitySearch`; new export `Combo_SOH_Rando_GetPortalOpen()` returns it. **Contract:** call it
right after `GetReachableChecks` — it describes that owned-set. Piggybacking is deliberate; a second
traversal per fixpoint iteration would roughly double gen time. Any age, not child-only: the
age/time/key requirement is already in the entrance condition (`market.cpp`), so with vanilla entrances
it collapses to child-day on its own, and under interior entrance shuffle the mask-shop scene can sit
behind a different door.

**`combo/rando/CrossWorldRando.h`:** `OracleFns` gains a nullable `GetPortalOpen` (MM leaves it null).
`CrossWorldCombinedFill` drops `portalCheckName` and reads the gate off the OOT oracle **immediately
after** the OOT query in each fixpoint iteration, before any MM check is credited — that ordering is
what makes it sound. Latched (monotone) for the rest of the fixpoint. Retry/validation conditions are
unchanged: `mmAdvUnreachable > 0` is already fatal in every mode, so a closed portal fails the pass.

- **NO_LOGIC bypass:** the gate is skipped entirely (`portalGated == false`). An impossible seed is that
  mode's point.
- **Hard fail on missing export:** any non-NO_LOGIC mode with a null `GetPortalOpen` returns
  `success=false` naming the export. Silently degrading to ungated would reproduce exactly this bug, and
  stale-DLL mismatches are a known hazard here. Both entry points also refuse up front when the other
  oracle exports resolved but this one didn't: the launcher errors instead of taking its no-logic
  fallback (which would have generated an ungated seed), and headless hard-fails on required exports.

  The gate is bypassed for NO_LOGIC in `ComboPlaythrough.h` too (`portalGated` parameter), so the hint
  pare-down and the fill agree; otherwise a NO_LOGIC seed's `MmOnlyMajoraGoal` could never be met and
  every advancement item would be classified required, flattening WotH/Foolish hints.

**`combo/rando/ComboPlaythrough.h`:** the same latched gate in `RunPlaythrough` (sphere trace + the
full-inventory "ever reachable" pass) and in `PareDownPlaythrough`'s `winsWithout`, or the
`--playthrough` validator would keep certifying these seeds beatable. The reachability memo now caches
the portal bit next to the set (`ReachResult`): a memo hit runs no search, so reading the DLL's bit
afterwards would be stale.

**`soh/.../3drando/fill.cpp` (`ComboFillConfined`):** the Mask Shop Key is filled within
`ctx->allLocations` (OOT-only), which keeps it out of the cross-world pool. The `RSK_COMBO_FORCE_MASK_SHOP_KEY`
setting that used to force it onto a fixed early check is **deleted**: its target was
`RC_KF_BEHIND_MIDOS_RUPEE`, an `RCTYPE_FREESTANDING` location, so with Shuffle Freestanding off (the
default) it was absent from `allLocations` and the force silently degraded to `AssumedFill` — it had
likely never worked for child starts. Measured over 10 seeds on adult + song-only Door of Time +
songsanity, forcing changed the hard-failure rate not at all (1/10 either way); it only cut retry churn
~41%. Not worth a user-facing switch whose "off" position is strictly worse.

**Deliberately NOT done:** hand-enumerating the portal's prerequisites (Ocarina / Song of Time /
`RG_OPEN_CHEST` / stones) anywhere. That would re-encode `market.cpp` + `temple_of_time.cpp` in a second
place and go stale. They are *derived* per seed instead — see below.

### Portal-aware fill (2026-07-26, same change)

The gate alone left a cliff: `AssumedFill` assumes every not-yet-placed item is owned, so a prerequisite
could land late, `portalOpen` flip false, and **every** remaining MM check vanish at once — MM items
dead-end. ~1/10 hard failures on adult + song-only Door of Time + songsanity. Fixed in three parts.

**Mask Shop exclusions.** The scene never runs, so everything in `RR_MARKET_MASK_SHOP` is uncollectable.
`RC_MK_MASK_SHOP_SIGN` is **not registered** under `COMBO_BUILD` (`ShuffleSigns.cpp`), which leaves its
`locationTable` slot at `RC_UNKNOWN_CHECK` → `GenerateLocationPool` and the check tracker both skip it. An
exclusion set or a dump filter would have kept it visible in the tracker. `RSK_MASK_SHOP_HINT` is forced
off in `FinalizeSettings` — `RH_MASK_SHOP_HINT` is delivered inside that scene, so leaving it on silently
burns a hint. `RC_MASK_SHOP_HINT` is an `OtherHint`, never in `allLocations`; nothing to do.

**Derived prerequisite set (`CrossWorldCombinedFill`).** A **sufficient witness**, built forward from an
empty owned set, not a required set: remove-one minimization fails when routes are interchangeable (Song
of Time vs. an entrance-shuffle route — dropping either alone keeps the portal open, so neither looks
required and nothing gets constrained). Each round bisects the canonically-sorted OOT advancement pool for
the item that flips `GetPortalOpen`, adds it to the witness and drops everything after it: O(log n) queries
per witness item. RNG-free so it cannot shift the seeded stream.

The probe is `ootClosedFixpoint`, not a single query, and that detail is the whole correctness argument.
Only `ootForcedOwned` is owned outright; an OOT `fixed[]` item is credited **when its check is reachable**,
which is exactly what `reachableFixpoint` does in the real fill. Owning `fixed[]` items outright instead
looks self-consistent (the Tier-1 check agrees with the derivation) but is optimistic in the same direction
as the derivation, so nothing ever detects the disagreement with the real model — and on default settings
(`RSK_SHUFFLE_SONGS` = Song Locations) Song of Time is a `fixed[]` entry, so the witness would collapse to
`{Ocarina}`, Phase A0 would place the Ocarina in a child-only area that really needs Song of Time first,
Tier 1 would pass, and the seed would deadlock. Where the whole requirement set is `fixed[]`, the witness
would come out empty and Phase A0 would not run at all. Budget `kMaxDeriveQueries = 1500` (queries, not
probes — each probe is a fixpoint); over it, warn and fall through to the old unconstrained behaviour.

**Prerequisites placed first (Phase A0).** Before general placement — mixing them into the normal random
order would let one land at position ~400/460, keeping MM locked for most of the fill so MM receives
almost only junk (a silently bad seed, worse than the failure being fixed). Candidates come from
`ootClosedFixpoint`: an OOT-only fixpoint with the portal shut, nothing assumed beyond forced-owned items,
MM never queried. Each item is chosen **randomly** across that whole valid set — variety comes from the
choice, not the ordering. (A deterministic first-match put the key on the same check five attempts running
and burned the entire retry budget.)

**Same constraint on the soh side**, because that layer places some of the carriers itself:
`ComboFillPortalClosed` (`fill.cpp`, `COMBO_BUILD`) is an assumed-fill variant that assumes **nothing**
from the free pool — candidates are only what's reachable from starting inventory plus already-placed
items. `ComboFillConfined` routes the Mask Shop Key and `PlaceRestrictedSongs` through it,
unconditionally; items with no such check fall through to the normal `AssumedFill`, so it is never worse
than before, and it logs placed-vs-fell-through so the path can't silently become a no-op. The combo layer
cannot fix the key at all: it arrives as a `fixed[]` entry the cross-fill never re-fills or validates.

*Not* wired into `RandomizeDungeonRewards`: its End-of-Dungeon branch fills the 9 boss checks, none of
which are reachable from starting inventory with nothing placed, so every candidate set would be empty —
9 wasted `ReachabilitySearch` calls for no placements. The plan's "spiritual stones" case is Own
Dungeon/Vanilla anyway, which goes through `RandomizeOwnDungeon`/`PlaceVanillaItem`; when rewards are
shuffled Anywhere they land in the cross pool and the derivation picks them up like any other item.

**Failure policy.** Tier 1 — portal still shut after the prerequisites are placed: repick just those,
`kMaxPrereqTries = 4`. (Phase A0 runs before any general placement, so a repick resets `placements` to
`lockedPlacements` and costs nothing but the prerequisite choices.) Tier 2 — budget exhausted: fail the
pass into the retry loop, `kMaxPasses = 3` × `kFillAttempts = 2` (`CrossWorldRando.h:171-172`), down from
10 × 5 — the old ceiling is
what produced the 300-800 s waits, and 15 still covers the observed pre-fix tail (seeds seen succeeding on
attempt 4 and pass 10). Both are pass counts, never wall-clock: a time limit makes success
machine-dependent and breaks seed sharing. All three budgets are `constexpr` in `CrossWorldRando.h`;
`ComboShip.cpp` and `comborando` both read `kFillAttempts` from there, since headless seeds only reproduce
in-game ones while the two loops agree. Tier 3 — the derivation finds the portal unreachable even with
everything owned: **warn loudly and generate anyway**, since a prediction of structural impossibility was
already made once and proved wrong. Terminal failures now name the last pass cause instead of "assumed
fill failed".

## MM rando save always SAVETYPE_RANDO (2026-07-31)

A player reported Song of Time wiping all Stray Fairies and dungeon Small Keys. That wipe
(`z_sram_NES.c:687-691`) is correct *vanilla* MM behaviour; only the rando-only `AfterEndOfCycleSave`
hook (`Rando/MiscBehavior/OnCycleSave.cpp`) restores them, and `COND_HOOK` tests `IS_RANDO` **once, at
registration** (fired from `title_setup.c` on every MM entry). So a `SAVETYPE_VANILLA` MM save silently
disables it — plus every other `IS_RANDO` behaviour, and `BenJsonConversions.hpp` then omits the whole
`rando` block from the save.

ComboShip could reach that state two ways, both now closed:

- **Stale placement cache.** `g_PendingMMPlacements` was set only at generation / seed-reload and
  *cleared after the first file creation*, never repopulated. Creating a second save file (or erase +
  re-create) without re-generating fell through to a vanilla MM save, while `g_ConsolidatedJson` was
  *not* cleared — so the slot still looked like a valid seed (baked `combo.rando`, randomized OOT).
  Fixed by deleting the cache: `Combo_OnOOTSaveInit` re-derives MM's apply payload from the bound
  consolidated seed on every creation, via the new `ComboRando::ApplyPayloadFromConsolidated`
  (`combo/rando/CrossForeign.h`, extracted from the reconstruction `Combo_OnReloadRequest` already
  used). The `MM_InitSaveFile` vanilla fallback and that now-dead export are gone.
- **Silent catch.** `MM_InitRandoSaveFile`'s exception path marked the save `SAVETYPE_VANILLA`. It still
  rebuilds the playable baseline (the rando strips run before the apply, so a bare return would persist
  a soft-locked slot) but keeps `SAVETYPE_RANDO` and now returns nonzero; the launcher logs loudly. Same
  for the empty-placement early return.

Tripwire: `Combo_LoadMMSaveFile` logs an error whenever a loaded MM save isn't `SAVETYPE_RANDO`.
Already-broken saves are not repaired — re-create the file. The legacy population from before this was
caught is retired by the 0.3.0 container gate (see below).

### Residual key-loss gaps closed (2026-08-22)

The 2026-07-31 pass covered every *creation* path. A re-audit found four more ways the same symptom
(Song of Time eating Small Keys) still reached players.

**Loading never creates or persists.** `SaveManager_LoadSaveFile` used to build *and write* a fresh
`SAVETYPE_VANILLA` save whenever the container had no `mm` section — reachable from the read-only dormant
peek (`Combo_OnOOTSaveLoad` → `MM_LoadSaveForCombo`), which permanently poisoned the slot. That block is
gone. The function now returns a code (`0` ok, `-1` missing, `-2` unreadable, `-3` migrate, `-4` no
`newCycleSave`, `-5` parse throw), `Combo_LoadMMSaveFile` adds `-6` for a non-`SAVETYPE_RANDO` save, and
every failure parks `gSaveContext.fileNum` at `0xFF` and clears `saveType`. Both halves of that matter:
`0xFF` is the "no save" sentinel `Combo_MM_GiveDormantResolved`, `MM_MarkForeignObtained` and MMAnchor's
`PumpDormant` all test, so a stray write lands *nowhere* rather than persisting the previous slot's save
(or zeroed vanilla BSS) into the failed slot; and since `fileNum` is signed and `0xFF` still passes the
peek trackers' `>= 0` test, only the cleared `saveType` (→ `IS_RANDO` false) stops them from drawing the
previous slot's save as this one — `ItemTracker`'s peek gate was missing that `IS_RANDO` term and now has
it. The dormant peek only marks a slot resident when the load returned 0, so it is strictly read-only and
fail-closed: it never rebuilds, it just goes blank.
`SaveManager_SysFlashrom_WriteData`'s owl branch also used to emit an `owlSave`-only section when its
pre-read failed, which nothing could ever load again; under `COMBO_BUILD` it now seeds `newCycleSave` from
the owl snapshot (resuming a little late beats a dead slot).

**No rebuild, no repair, no blocked entry.** ComboShip never blocks MM entry *and* never repairs a save.
There is deliberately nothing between those two: a missing or unloadable `mm` section means either the
file was created with **no seed bound** — which `Combo_OnOOTSaveInit` already refuses loudly, writing no
`mm` section at all — or the file is damaged. In both cases the load logs an error, the fail-closed
sentinel above keeps stray writes and tracker draws off the slot, play proceeds, and the remedy is
re-creating the file. `title_setup.c` therefore just calls `Combo_LoadMMSaveFile` and ignores the code;
the return value's only consumers are that log and the dormant peek's success check.

**Legacy broken saves are retired by the `0.3.0` container gate, not by runtime repair.**
`LoadOrCreateContainer` backs up any container whose `comboRelease` differs in `major.minor` and starts
fresh, so the pre-0.3.0 population poisoned by the old load-side auto-create is invalidated wholesale —
there is no migration path for a save whose MM half was silently vanilla for an unknown stretch of play,
and inventing one at runtime would only mask the bug. `SaveManager_InitNewSaveForSlot` does stamp
`SAVETYPE_RANDO` before its write (it persists, and it is a combo-only function), so the legitimate
creation path can never leave a vanilla MM save in the container even transiently.

**Key-mirror safety net.** A small-key check left `shuffled == false` delivers through vanilla `Item_Give`
(`z_parameter.c:4228`), which bumps `inventory.dungeonKeys` but not `rando.foundDungeonKeys`; the cycle
restore then truncates keys down to the stale mirror. A `COND_ID_HOOK(OnItemGive, ITEM_KEY_SMALL, IS_RANDO)`
registered in `Rando::MiscBehavior::OnFileLoad()` (so it re-registers per `OnSaveLoad`, honoring the
`COND_*` re-sample invariant) raises the mirror to the inventory count. It gates on
`Map_IsInDungeonOrBossScene` because outside a dungeon `gSaveContext.mapIndex` is the overworld minimap
index, which aliases key indices. Idempotent, monotonic, and a no-op after a rando grant. The two paths
that could produce such a check are now loud rather than silent: `MM_InitRandoSaveFile` counts unknown
checks/items and substitutes junk for an unknown *item* (keeping the check shuffled, so its vanilla key can
never take the vanilla path), and `Spoiler/Apply.cpp` forces `shuffled = true` + `RI_JUNK` when an absent
check's vanilla item is `RITYPE_SMALL_KEY`. Small keys are always shuffled in MM rando, so that is a
provable anomaly — every other absent check keeps its legitimate vanilla revert.

**Skeleton Key self-heals.** `Rando::GiveItem`'s `RI_SKELETON_KEY` case gated the mirror write on the
*inventory* count, so it could not repair a desync. It now raises both counters independently to
`max(current, N)` from a shared table (`Rando::skeletonKeyCounts`) — never lowering either, healing `-1`
sentinels and drift in both directions. The headless oracle (`GiveItemForOracle`) had no
`RI_SKELETON_KEY` case at all, so key-gated regions stayed unreachable during fill; it now shares the same
table, and its four `RI_*_SMALL_KEY` cases normalize the mirror sentinel before bumping instead of a bare
`++`. Consequence: newly generated skeleton-key seeds may place differently now that fill reachability is
correct. Stored seeds re-apply saved placements and are unaffected.

**Three edits are deliberately un-guarded**, because each is behavior-neutral upstream rather than a
combo deviation: the `z_sram_NES.c:1279` moon-crash `memcpy` now targets `gSaveContext.save` like the
sibling read two lines up (`save` is `SaveContext`'s first member, so the bytes landed identically
before); `GiveItem.cpp`'s `RI_SKELETON_KEY` rewrite and the four `RI_*_SMALL_KEY` cases only ever raise
counters that vanilla MM rando already intended to be equal; and `Rando.h`'s `skeletonKeyCounts` table
plus `Rando::AddSmallKey()` are pure factoring of constants and arithmetic that already existed inline.

**Anchor.** See `anchor.md` — MM's `HandlePacket_UpdateTeamState` wholesale-replaced `saveInfo`/
`shipSaveInfo` (including `saveType` and the key counters), and the cycle-save broadcast could outrun the
restore hook. Hook execution order is *not* registration order (`RegisteredGameHooks<H>::functions` is an
`std::unordered_map`), so the fix defers the broadcast rather than ordering the hooks.

## Per-seed spoiler names + shop-only prices (2026-07-31)

**Spoilers no longer overwrite each other.** Generation wrote a single
`Randomizer/Last-Generated-Randomizer.json` (`ComboRando::PendingPath()`), so every new seed clobbered
the previous one. Replaced with `ComboRando::ComboSpoilerPath(fileHash, stem)` →
`Randomizer/Combo-23-48-56-60-85.json`, built from the same 5 hash-icon indexes SoH names its own
spoilers with (`spoiler_log.cpp`). The newest is remembered in `CVAR_GENERAL("ComboSpoiler")`, mirroring
SoH's `SpoilerLog` CVar, via new `SOH_Set/GetComboSpoilerPath` exports — the launcher has no CVar access
of its own. The file-select auto-reload reads that CVar instead of a fixed path.

Two traps this had to avoid:

- **CVars are main-thread only.** `libultraship`'s `ConsoleVariable` map is completely unlocked, and
  `Save()` iterates it while ImGui touches CVars every frame. `RunComboFill` runs on a worker thread, so
  it only *writes the file* (`WriteComboSpoiler`); `Combo_FinalizeGenerate` sets the CVar
  (`RememberComboSpoiler`). Same hazard the main-thread-only placement apply already documents.
- **The plandomizer export** wrote to the pending path; under per-seed naming that would overwrite the
  source seed with the edited copy, so it writes `Combo-Plando-<hash>.json` instead.

Nothing reads `Last-Generated-Randomizer.json` any more; an install with only that file has no
remembered seed until the next generate or drag-drop.

**`mm.prices` is now shops only.** It carried a price for ~every shuffled check (390 of 392 placements,
against 104 of 1246 on OOT's side). Root cause is upstream: `GeneratePools.cpp`'s tingle-shop guard is
`if (type == RCTYPE_TINGLE_SHOP && shuffle == NO) continue; else roll price;` — the `else` binds to the
whole compound condition, so it rolls for every check that got past the shuffle gates. With tingle
shuffle on, the `continue` is unreachable entirely.

Not fixed locally: `Ship_Random` is the fill's own stream, so dropping ~390 draws per generation would
shift every seed and break reproduction of existing spoilers. Filed as a 2Ship upstream bug. Instead
`MM_DumpRandoStaticData` emits only `RCTYPE_SHOP` / `RCTYPE_TINGLE_SHOP` into the spoiler while
`sMMComboCheckPrices` still captures the full set for the oracle. Safe because all 37 checks using
`CAN_AFFORD` are exactly those 25 + 12, and the only runtime readers of `.price` are the shop/tingle
actors (`EnGirlA`, `EnBal`, `EnIn`, `EnTab`).

**The spoiler's `playthrough` steps are plain strings.** They were objects
(`{check, game, item, foreign}`), which reads as noise for something a player scans. Now each sphere's
`steps` is a string array of `"[OOT] Check --> Item"`; cross-game placements aren't marked, since which
game owns an item isn't actionable. `RunPlaythrough` still emits the structured form — the headless
`--playthrough` validator's affordability canary needs `game`/`check`/`item`/`foreign`/`advancement` —
so the flattening happens in `ComboRando::PlaythroughLines`, applied only where the consolidated spoiler
is assembled. The validator builds its own `pt1` from its own `RunPlaythrough` call and never reads the
spoiler's section, so the two formats don't collide.

## Foreign traps fire on the finder, and use each game's curated trick names (2026-08-03)

**Why (effect):** a foreign trap did nothing to the player who found it. MM's `CheckQueue` foreign
branch showed "You found &lt;disguise&gt;!" and called `SendForeignCheck` — mailing the trap into the
other game's save — so the freeze never happened where it was collected. Native `RI_TRAP` by contrast
shows `GetTrapMessage()` and calls `OfferTrapItem()`.

**Why (names):** both games ship curated near-miss name tables — OOT's `trickNameTable`
(`soh/soh/Enhancements/randomizer/Traps.cpp`, trilingual) and MM's `fakeItemNames`
(`mm/2s2h/Rando/StaticData/Items.cpp`, English) — but the combo layer used neither. `MakeTrickName`
only doubled a letter, so a disguised trap read as "Ganon's Souul" instead of "Rauru's Medallion".
Note upstream MM's own fallback is broken (`fakeItemName` is still empty when the `else` runs, so it
indexes an empty string), which is why the curated table matters rather than the fallback.

**Trap identity** now rides in the seed. Both dumps already emitted a per-item `trap` flag
(`rg == RG_ICE_TRAP` / `id == RI_TRAP`) but only `AssignTrapDisguises` consumed it, to pick disguises.
It now also stamps `fm["trap"] = true` — **before** the no-candidate bail, so a trap that got no
disguise is still flagged — the emitter writes it into each `foreign[]` entry, and `ForeignItem` gained
`bool trap`. Absent in older saves → defaults false → previous behaviour, so this needs a regenerated
seed to take effect.

**Firing:** each game springs its **own** flavour, so an OOT Ice Trap found in MM becomes an MM trap
and an MM trap found in OOT becomes OOT's freeze. Porting trap implementations between engines would
be a lot of work for no player-visible gain.
- MM (`Rando/MiscBehavior/CheckQueue.cpp`): `GetTrapMessage()` + `OfferTrapItem()`, no cross-grant.
  Fires on every collection, matching native — a Song of Time cycle reset re-arms a native trap check,
  so a foreign one should re-arm too.
- OOT (`Enhancements/randomizer/hook_handlers.cpp` `OOT_DeliverForeign`): `FreezePlayer()` directly.
  **Not** `pendingIceTrapCount++` — that counter is consumed by `VB_SHORT_CIRCUIT_GIVE_ITEM_PROCESS`,
  which has already run by grant time, so incrementing it springs the trap on the player's **next**
  pickup and short-circuits that item's presentation instead.
- OOT text (`Messages/ItemMessages.cpp`): a foreign trap taunts with OOT's real ice-trap tables via a
  new `Rando::Traps::BuildIceTrapMessageNamed`, naming what it pretended to be. The stock
  `BuildIceTrapMessage` resolves the name from the draw entry, which for a foreign sentinel would read
  "Combo Foreign Item" — and a foreign disguise may be an item of the *other* game with no local
  `RandomizerGet` to resolve at all.

**Anchor teammates still get trapped.** The grant and the broadcast were bundled in one branch; only
the local cross-grant is skipped. `Anchor_BroadcastCrossItem` / `MMAnchor_BroadcastCrossItem` still
fire, and the receive path springs the trap on teammates (`Packets/GiveItem.cpp`). Verified with two
clients in OOT (2026-08-03): both froze once and the finder was not re-frozen, so the broadcast is not
echoed back to the sender. Note a teammate playing the *other* game still banks the trap and springs
it on switch — that is the item-routing model, not a bug in this change.

**Trick names:** both games expose their tables through small `COMBO_BUILD` accessors
(`Rando::Traps::GetTrickNamesEnglish`, `Rando::StaticData::GetTrickNames`), emitted as `trickNames`
beside the existing `advancement`/`trap` flags and parsed into `ForeignItemMeta`.
`AssignTrapDisguises` prefers a curated name and falls back to letter-doubling only where an item has
no entry. English only — OOT's table is trilingual but the foreign schema carries single strings, so
localisation would mean widening `fakeTrickName` everywhere it is consumed.

**Known nit:** the Similar fallback doubles punctuation (`Tingle''s Clock Town Map`). Upstream skips
spaces but not apostrophes. Kept as is so Similar seeds stay byte-identical.

**Ice Trap Names (2026-10-09):** OOT's `IceTrapNames` option (dump `accessibility.iceTrapNames`) now
names **every** foreign trap, including MM "Knockoff Item" traps shown in OOT. That is a deliberate
deviation: native MM has no such option. Identical = the disguise's real name; Similar = the behaviour
above; Misspelled (Vowel) / (Duplicate) mirror soh `text.cpp` (letters only); Revealed = the trap's own
name ("Ice Trap (OOT)" / "Knockoff Item (MM)") with the disguise model kept. Each disguised trap still
takes exactly one RNG draw for its name, so changing the option never moves models or placements.
Known, unchanged: combo's OOT pickup text names the trap by `fakeTrickName`, native by the real name.

## MM oracle: zeroed inventory read as "owns Ocarina" (2026-08-09)

`Combo_MM_Rando_Reset` (`mm/2s2h/BenPort.cpp`) resets the headless oracle save with a whole-struct
`memset(0)`. MM's `ITEM_OCARINA_OF_TIME` is item id **0** and `HAS_ITEM` is an equality compare
(`INV_CONTENT(item) == item`), so a zeroed slot reads as "ocarina owned" — every song became playable
from sphere 0 and the fill placed MM's ocarina arbitrarily late (player-reported unbeatable seed:
Snowhead at sphere 10, ocarina at sphere 23). A real fresh save inits `inventory.items` to
`ITEM_NONE` (0xFF, `z_sram_NES.c`). Masked whenever `RI_OCARINA` was a starting item (the default
kit); exposed by `gRando.StartingItems: []`, which shuffles the kit into the pool. The
`--playthrough` validator shares the same oracle, so it could not catch it.

Fix: after the memset, re-init `inventory.items` (48 slots, items + masks) to `ITEM_NONE`, plus a
one-time sweep asserting no inventory-slot item reads as owned on the empty context.

## MM oracle: unshuffled checks give their vanilla item (2026-10-12)

MM's native fill credits the vanilla item of every reachable check, shuffled or not
(`GlitchlessLogic.cpp`). GeneratePools skips option-gated checks before stamping them, so they never
reach the dump and the combo oracle never owned their items. With MM songs set to Vanilla, Oath to
Order was never owned, the Moon stayed shut and every seed failed as `UNBEATABLE(majora=0)`.

Fix: `MM_DumpRandoStaticData` builds `sMMComboVanillaGives` from every logic-region check that is not
in the pool and not emitted to `fixed`, keeping only non-junk items. `Combo_MM_Rando_GetReachableChecks`
gives each one (once per query) inside its fixpoint when the check's logic passes.

| Unshuffled when | Vanilla items credited |
|---|---|
| Songs = Vanilla | 11 songs |
| Gold Skulltulas off (default) | 60 tokens |
| Owl statues off (default) | 10 owl activations |
| Frogs off (default) | 4 frogs |
| Shops off (default) | 2 Hero's Shields (Trading Post, Zora Shop) |
| Tingle shops off (default) | 12 maps |

- Boss remains stay on the `fixed` path, so they are excluded here and credited once, as before.
  Moving them would drop them from the spoiler and change in-game delivery.
- The dump JSON is unchanged; it feeds the seed-hash icons.
- The map belongs to the last dump. Every oracle session starts with a dump under the seed's settings.
- Default seeds now own tokens, frogs and owls in logic, so placements differ from older builds.

## Hints never target non-shuffled placements (issue #132, 2026-08-14)

**Why:** Native only hints locations that went through a shuffle fill (`ItemLocation::SetAsHintable`,
enforced at `hints.cpp` `FilterHintability`). The combined fill merges each dump's `fixed[]` (confined)
placements into the flat spoiler maps, and the cross-hint layer filtered only on `advancement` — so
gossip stones hinted own-dungeon keys, dungeon rewards, min-set Buy items, excluded checks and MM's
non-shuffled Boss Remains, and an area could turn "way of the hero" off its own confined boss key.

**`soh/soh/OTRGlobals.cpp` (`SOH_DumpRandoStaticData`):** each `fixed[]` entry now emits
`"hintable": GetItemLocation(rc)->IsHintable()` — captured here, right after `ComboFillConfined()`,
because the oracle's per-query `ItemReset()` wipes the flag long before the hint dump runs.
`SOH_DumpRandoHintData` additionally emits `"hintAccessibleChecks"`, mirroring `CreateStoneHints`'
two `SetHintAccesible` cases (Song from Impa with Zelda's letter unshuffled; ToT Master Sword).

**`soh/.../3drando/fill.cpp`:** the combo-only Mask Shop Key confinement now passes
`setLocationsAsHintable = true` — it's a genuinely shuffled item that native would place hintable.

**MM (`mm/2s2h/BenPort.cpp`):** the dump's `fixed[]` splits — confined pre-placements emit
`"hintable": true` (`PreplaceConfinedItems` sets `shuffled = true`), the ComboShip Boss Remains block
emits `false`. `MM_InitRandoSaveFile` also clears `shuffled` on every `RCTYPE_REMAINS` check when
`RO_SHUFFLE_BOSS_REMAINS` is off (the spoiler apply stamps `shuffled = true` on all payload checks),
restoring native state for MM's own stone draw, tracker, prices and the Saria hint. `randoItemId` is
untouched — remains delivery resolves from it, never from `shuffled`.

**Forced placements:** the fill spoiler now carries `startKnown` (forced checks, e.g. Link's Pocket
— skipped by the dump's `fixed[]`, owned at start); CrossHints folds them into the same set, matching
native's `RA_LINKS_POCKET` exclusion.

**`combo/rando/CrossHints.h`:** `nonHintable` (both dumps' `fixed[]`, `"oot:"/"mm:" + check`) stamps
`HintCandidate::hintable`. Candidates are kept either way — the Ganondorf/altar/always item lookups and
`areaHasMajor` still need the FULL view; only the stone-draw sites filter: Song/Overworld/Dungeon and
NamedItem/Random pools, MM's `gossipPool`, and always-hints (an excluded always-check is junk-filled
non-hintably). WotH now needs a `hintable && required` check in the area; the foolish universe and the
`areaHasMajor` signal stay unfiltered (native counts majors regardless of hintability). Start-known
checks are pre-inserted into `usedCheckKeys` after the always block, matching native's ordering.

**Absent flag = old DLL:** `hintable` defaults to true (previous behavior) and a dump with a non-empty
`fixed[]` carrying no `hintable` key logs one warning naming the DLLs to rebuild. Hint TEXT for a given
seed changes versus older builds (smaller pools -> different draws); placements are untouched and the
same-seed byte-identity protocol still holds.

**Known remaining gap (pre-existing):** native reserves its static-hint targets (`FindItemsAndMarkHinted`
— the Light Arrows check, altar-named rewards) before stone hints, so stones never re-hint them; the
combo distributor doesn't, and MM's cross `gossipPool` doesn't consult `usedCheckKeys` either — a stone
may duplicate a static hint's target. Duplication only, never a non-shuffled target.

## Container Matches Contents dresses foreign checks as the real item (issue #103, 2026-08-10)

Both foreign sentinels are hard-typed junk (`itemTable[RG_COMBO_FOREIGN]` = `ITEM_CATEGORY_JUNK`,
`RI_COMBO_FOREIGN` = `RITYPE_JUNK`), so every CMC surface — OOT chests + the Shuffle* containers, MM
chests/grass/pots/barrels/crates — rendered every cross-game item as junk.

**Seed schema:** `foreign[]` entries gain `category` — `CwCatName(p.item.cat)` stamped by the fill
(the per-item `category` both dumps already emit in `pool[]`), carried by `BuildForeignArray` /
`ForeignItem`. `CwCat::UNKNOWN` is omitted so consumers fall back to
`advancement ? major : junk` (also the rule for pre-category seeds and plando imports, which cannot
compute categories; the plando writer carries `category` over for unchanged rows like the disguise
fields). Traps always classify **major** — OOT-native parity (`RG_ICE_TRAP` is MAJOR; a junk-looking
container never gets opened, so the trap would never fire) — deliberately diverging from MM's native
`RI_TRAP` = LESSER. `advancement`/`trap` are now emitted only when true (loaders already default
false), and `checkArea` is no longer persisted: its only reader was `CrossHints.h::Generate`, which
now derives the area from its own `ootChecks` table (same `sohHintDump` source, same
empty-→checkName fallback, so hint text is unchanged).

**OOT consumption:** `OOT_GetForeignCategory(rc)` (`hook_handlers.cpp`, per-rc cache invalidated by
`g_ootForeignGen`); `GetFinalGIEntry` overrides `giEntry.getItemCategory` for the sentinel inside
the existing `COMBO_BUILD` block — the table entry stays junk. MM-only `mask`/`strayFairy` map to
MAJOR (no OOT textures). `Randomizer_AdjustItemCategory` early-returns for the sentinel so OOT's
Skeleton Key cannot junk a foreign MM small key. The skip-animation classification in
`RandomizerOnPlayerUpdateForRCQueueHandler` is intentionally untouched (animation gate ≠ container
art).

**MM consumption:** `Rando::GetItemTypeForCheck(itemId, checkId)` (`ConvertItem.cpp`) resolves the
sentinel via `MM_LookupForeign` (category → `RITYPE_*`, same rules) and otherwise returns the old
`Items[ConvertItem(...)].randoItemType`; the 8 CMC draw sites in `Rando/ActorBehavior/` now call it.

## Mask Shop exclusion sub-options (#133/#134) (2026-08-15)

**Why:** the Happy Mask Shop scene is the OOT→MM portal, so two stock shuffles gate cross-world
routing: **Lock Overworld Doors** puts `RG_MASK_SHOP_KEY` in the pool, and **Interior Entrances** can
move the portal behind an arbitrary door. Two default-off opt-outs let players keep the portal
predictable: `RSK_EXCLUDE_MASK_SHOP_KEY` ("Exclude Mask Shop Key", CVar `ExcludeMaskShopKey`) and
`RSK_EXCLUDE_MASK_SHOP_ENTRANCE` ("Exclude Mask Shop", CVar `ExcludeMaskShopEntrance`). Both are
children of their parent setting, `defaultHidden` and revealed by the parent's callback.

**Touches** (all `soh/soh/Enhancements/randomizer/`, marked `// ComboShip: (#133)` / `(#134)`):

- `randomizerEnums/RandomizerSettingKey.h` — two keys before `RSK_MAX` (spoiler settings are
  name-keyed, so appending is safe).
- `soh/assets/custom/lang/en_US.json` — `exclude_mask_shop_key` / `exclude_mask_shop_entrance` name +
  description (upstream moved option text there; `option_descriptions.cpp` is gone).
- `settings.cpp` — option creation + parent Hide/Unhide callbacks (`RSK_LOCK_OVERWORLD_DOORS` gained
  its first callback), menu groups (`RSG_MENU_SECTION_AREA_ACCESS`, `RSG_MENU_SECTION_ENTRANCES`, plus
  legacy `RSG_OPEN`/`RSG_WORLD` for consistency), `FinalizeSettings` coupling, `RandomizeAllSettings`
  skip-list.
- `3drando/item_pool.cpp` — the `RG_MASK_SHOP_KEY` pool add is skipped when excluded.
- `3drando/starting_inventory.cpp` — `AddItemToInventory(RG_MASK_SHOP_KEY)` so logic/oracle own it
  from sphere 0; the market entrance condition collapses to child+day.
- `savefile.cpp` — the matching runtime grant in `Randomizer_InitSaveFile`.
- `entrance.cpp` — the mask-shop entrance is erased from the Interior pool.

**`RAND_INF_MASK_SHOP_KEY_OBTAINED` only, not `RAND_INF_MASK_SHOP_UNLOCKED`.** `LockOverworldDoors.cpp`
reads UNLOCKED for door state and KEY_OBTAINED for "have key". Granting only the latter keeps the door
visibly locked until the player opens it once, matching how a found key behaves, and shows the key in
the item tracker.

**Erase ordering.** The `std::erase_if` sits *after* the `SpecialInterior` append (the mask shop is in
the base Interior list, but this keeps the erase applying to the fully assembled pool) and *before* the
decoupled reverse push, so the reverse entrance is never pushed either and decoupled mode needs no
separate handling. Mixed pools are assembled later from these pools, so
they inherit the exclusion. `CreateEntranceOverrides` skips unshuffled entrances, so no override is
emitted and runtime keeps the identity mapping — no save/serialization change.

**Coupling.** `Context::FinalizeSettings` force-clears each child when its parent is off, so a spoiler
never claims an exclusion that had no effect; every consumer additionally `&&`s the parent.

**No `#ifdef COMBO_BUILD`.** The neighbouring `RSK_MASK_SHOP_HINT` ifdef guards a *forced* deviation.
These are default-off opt-ins that are coherent in vanilla SoH too, so they carry `// ComboShip:`
markers instead — which is what identifies combo lines during upstream merges.

**Portal gate unchanged.** Both options only relax constraints, and the gate is region-based
(`RR_MARKET_MASK_SHOP` reachability) — see "Gate MM on the OOT→MM portal region (2026-07-26)".

## Starting Game: OOT / MM / Random (#135) (2026-08-15)

**What:** `gCombo.Rando.StartingGame` (0 = OOT, 1 = MM, 2 = Random) picks which game a new file boots
into. An MM start spawns the player in South Clock Town — the same place the portal arrives at — via
the existing launcher handoff: `Combo_OnOOTSaveInit` sets the slot's lastGame to MM, and
`Combo_ResumeMMIfLastSavedThere` does the rest. Boot order is unchanged (OOT first, MM eager-booted).
The resolved value is written to the spoiler as top-level `startingGame` ("OOT"/"MM") and is
seed-bound; every read defaults to "OOT", so old spoilers, saves and plando files still load.

**Random is resolved per generation attempt** from `ComboHash("startingGame:" + masterSeed) & 1`.
ComboShip.cpp and ComboRandoHeadless.cpp each hold a copy of that derivation; the string must stay
byte-identical or headless seeds stop reproducing in-game ones.

**Forced settings.** `Context::FinalizeSettings` (`#ifdef COMBO_BUILD`, reading `gComboStartingGameMM`)
forces, when the resolved start is MM:

- `RSK_STARTING_AGE` → Child. The Clock Tower door lands the player outside the Happy Mask Shop, and a
  child there can always walk back in.
- `RSK_FOREST` Closed → Closed Deku (Closed Deku / Open untouched), so an itemless child who saved and
  quit in OOT can always leave the forest and reach the Market.
- `RSK_EXCLUDE_MASK_SHOP_KEY` ON when Lock Overworld Doors is on, and `RSK_EXCLUDE_MASK_SHOP_ENTRANCE`
  ON when interior shuffle is on — the portal's own key/door must not sit behind the portal.

With the Lost Woods link on (below) the Mask Shop is not the portal: the forest and exclusion forces are skipped and
`RSK_SHUFFLE_CLIMB` is forced off instead; see "Lost Woods link".

Both force-branches are `else`-chained onto #134's force-clears, so parent-off still wins. As with
`RSK_WINCON`, the spoiler's `oot.settings` blob records the player's CVars, not the forced values; the
authoritative record is top-level `startingGame`.

**UI.** `SOH_RefreshComboStartingGameUI` greys out those three options with the tooltip "Starting Game
is Majora's Mask" — only under an *explicit* MM start. Under Random they stay editable and the force is
silent when MM rolls. `HandleStartingAgeUI` owns `RSK_STARTING_AGE` in both directions (it re-applies
the MM disable at its end), so the refresh can't undo its own unbeatable-config disable.

**Fill.** `CrossWorldCombinedFill` takes `GameId startingGame`; the whole reachability change is
`portalOpen = !portalGated || mmStart` in `reachableFixpoint`. MM's logic already roots at South Clock
Town unconditionally — today's fill just suppresses that root until the portal opens. The OOT side
still roots on OOT's own start-of-game regions; the transient "standing in the Market" state right
after the Clock Tower door is deliberately not modelled (an under-approximation, so sound).

The portal-prerequisite derivation and Phase A0 stay active under an MM start: there they are the
*re-entry* guarantee, not the entry one. Because `mmAdvUnreachable` no longer catches a closed portal
under an MM start, each pass additionally asserts `ootClosedFixpoint(placements, {}).portalOpen` — a
player who strays into OOT with nothing must always be able to walk back in. RNG-free, one portal-closed
fixpoint over the placements per pass, MM starts only. `ComboPlaythrough.h` mirrors the seed in
`RunPlaythrough`, `PareDownPlaythrough` and `everPortalOpen`.

**Fail policy.** Explicit MM that exhausts its attempts hard-fails, with an error naming the re-entry
requirement and telling the player to loosen the OOT access settings. Random silently pins the
remaining attempts to an OOT start after any failed attempt that resolved MM, and its last attempt
always resolves OOT — Random can never hard-fail on an MM start.

**Hints are unchanged (strict).** Recovery/witness items stay non-WotH under the strict counterfactual;
keeping the seed escapable is generation's job, not the hint layer's.

**Residual:** NO_LOGIC + MM start has no re-entry guarantee — that mode's point. No MM-side setter
exists (nothing in MM reads the value); add one when a consumer appears.

## Games: OoT only / MM only / Combo (OoTMM `games`)

Ported from Varuuna/ComboShip PR #246 (closed unmerged), commit `3ee5b0f4` "Games setting: OoT only, MM only, or Combo
(#22)". Combo menu "Games" (`gCombo.Rando.Games`: 0 = both, 1 = Ocarina of Time only, 2 =
Majora's Mask only; `combo/rando/ComboGames.h`). Seed-bound: the spoiler (and so the slot's `combo.rando`) records
top-level `games` = `"ootmm"` / `"oot"` / `"mm"`; absent = `"ootmm"`, so every older seed and save is a combo seed.

**Generation.** A solo seed still goes through the combined fill over both games, so both saves exist and every
existing path (save creation, foreign data, trackers) is unchanged, but nothing crosses between the games:
- `CrossWorldCombinedFill(..., games)`: every item only takes a check of its own game (Phase A draws among the item's
  own game's reachable checks and treats a game with too few as a dead end; Phase B fast-fills each game's checks with
  that game's items, in order; the pools are already balanced per game). Both games are rooted at their own starts
  (`portalOpen` from the start), no cross-game teleport songs are applied in logic, and the portal prerequisites
  (Phase A0) and the MM-start re-entry assertion are skipped. Combo seeds take the old code paths unchanged.
- The launcher and `comborando` (`--games ootmm|oot|mm`): the starting game is the played game
  (`ComboGamesStartingGameCfg`), Shared Items are off (mask 0), the Triforce Hunt puts every piece in the played game
  up to 50 (`ComboGamesOotPieces` / `ComboGamesMmPieces`, mirrored by `settings.cpp`'s menu-side split), the pare-down
  goal is that game's boss (`OotOnlyGanonGoal`, `MmOnlyMajoraGoal`; skipped for No Logic + OoT only) and the hints
  only target the played game's checks (`CrossHints::Generate(..., games)`).

**Runtime.** `SOH_SetComboGames` / `MM_SetComboGames` (pushed at slot bind, after generation, on reload) set each DLL's
copy; `Combo_GamesSolo()`:
- OOT: entering the Happy Mask Shop no longer switches to MM (`OTRGlobals.cpp` OnSceneInit); the Song of Soaring's
  owl chooser refuses like a no-warp room (`ComboOwlWarp.cpp`).
- MM: the Clock Tower's South Clock Town door no longer switches to OOT (`BenPort.cpp` OnSceneInit); OOT warp songs
  refuse like a room that forbids soaring (`WarpSongs.cpp`).
- Both: `Combo_RequestCrossSwitch` refuses (covers Cross-Games Farore's Wind and the console commands).
- `Combo_OnFinalBossDefeated` completes the run on the played game's final boss alone (`ComboBossesComplete`), so its
  own ending plays.

**What the WomboComboShip additions do in a solo seed.** Everything that carries items or state between the games
follows the same check:
- Generation (`RunComboFillBody`): Unified Inventory, the form logic credit and the cross-game entrance shuffle are
  forced off, so a solo spoiler has no `unifiedInventory`, `formLogicCredit` or cross layout and stores
  `lostWoodsLink: false`; `CrossWorldCombinedFill`
  applies no cross-game entrances in logic. `comborando` does the same for Unified Inventory.
- `DeliverCrossItem` (the launcher's cross-grant, also fed by Anchor) refuses.
- The merged pause menus read the other game's save through `Snapshot()` (`ComboPause.cpp`, both games); in a solo seed
  it reports nothing, so no foreign item is shown, equipped or used, and the OoT equipment face in MM is empty.
- Shared health, magic and ammo (`ComboHealth::Enabled`) is off, whatever the menu CVar says. It is a play-time switch
  that also halves heart values, so a solo file must not apply it.
- Not gated: the forms (`gCombo.Forms.InHyrule`): OoT's own Goron and Zora Masks still transform. The layout share
  (`ComboEquipShare`), the link state and the bottle shelf only act on a game switch or on a Shared Items mask, and a
  solo seed has neither.

**Menu.** Starting Game, Shared Items, Unified Inventory, the form logic credit and Cross-Game Entrances are greyed out
for a solo seed; Majora's Mask only greys out the same OOT options an MM start does
(`SOH_RefreshComboStartingGameUI`, `HandleStartingAgeUI`).

**Not changed:** the headless `--playthrough` and the sphere playthrough still apply cross-game teleports (a solo seed
is beatable without them, and both games are filled from their own starts); the other game's settings still shape its
own (unplayed) pool.

**Tested:** not yet in this tree. The PR's author reported headless runs and in-game checks on their own tree.

## Combo-owned unified Hint Tracker (#164) (2026-08-20)

**Why:** the Hint Tracker arrived in the 2026-07-13 soh merge as vendored OOT-only code, reachable
only from the OOT per-game tab. It is a poor fit for combo seeds even for OOT alone: combo injects
every hint as a pre-rendered MESSAGE hint (`SOH_ApplyComboHints`), so native's Journal view,
WotH/Foolish coloring and found-tracking are all dead. MM had no hint tracker at all. Replaced by a
combo-owned window under Settings, directly below Check Tracker, covering both games.

**No generator changes.** The tracker reads the seed's existing `hints` slice
(`combo/rando/CrossHints.h`): `hints.oot[] {checkName, type, messages[{en,de,fr}]}` and
`hints.mm {gossipPool[{weight,text}], itemLocations{item -> text}}`.

**New files (no merge risk):** `combo/gui/ComboHintTracker.h`/`.cpp` — the `"Hint Tracker##Combo"`
GuiWindow (the `##` tail keeps a distinct Gui-map/ImGui identity from OOT's native `"Hint Tracker"`)
plus the Settings panel. It draws only from plain strings the launcher pushes — no ResourceManager or
game-DLL dependency — so it renders under either foreground game with none of the dormant-draw
machinery the icon trackers need. `ComboTracker::ForegroundPaused` was de-`static`ed out of
`ComboTrackerSwap.cpp` so the window's OnlyPaused option reuses the same fail-open pause probe.

**Read-state store.** `.combosav` gains `combo.hintsRead`:

    "hintsRead": {
      "oot":      ["__GANONDORF__", "__STONE__3", ...],   // combo checkName keys
      "mmPool":   [0, 4, 7],                              // hints.mm.gossipPool indices
      "mmNative": [{ "check": "...", "text": "..." }],     // MM's own stone hints
      "mmNpc":    ["Great Fairy Sword", ...]              // hints.mm.itemLocations keys
    }

Absent means empty. Every bucket is set-semantics (insert-if-absent), so a hook that fires repeatedly
per textbox is free, and `FlushContainer` only runs on an actual insert. `mmNative` dedupes on `check`
alone (first write wins): a trap check's disguise name re-rolls per scene init, so comparing the whole
`{check, text}` object would append a fresh entry — and flush the container — on every talk.
`Combo_OnOOTSaveInit` erases `combo.hintsRead` unconditionally, not only on the rebake path: a slot
whose container survived a delete path arrives with no pending seed, and the new file must not inherit
the old one's read marks. `EraseComboContainer` pushes an empty slot -1 payload so a deleted slot's
hints stop showing on the file-select screen. MM-native stone hints have no stable upfront list (they
are composed at talk time from live save state), so they appear only as a "revealed" group built from
`mmNative`.

**Three new ABI points:**
- `soh.dll` `SOH_SetComboHintRevealCb(void (*)(int fileNum, const char* comboKey))` — OOT's
  `OnRandoHintRevealed` subscriber (registered once from `SOH_LoadComboRando`) maps the
  `RandomizerHint` back to the combo `checkName` it was applied from and reports it. Non-combo hints
  (native static hints, warp songs) and disabled hints are dropped.
- `2ship.dll` `MM_SetComboHintRevealCb(void (*)(int fileNum, int kind, int poolIndex, const char* key,
  const char* text))` — kind 0 = cross `gossipPool` pick (by index, from a new report-only out-param on
  `EnGs.cpp GetRandomCheck`), 1 = native MM stone hint (key = combo-spoiler check name, plain text),
  2 = NPC `itemLocations` hint (key = item friendly name, reported where
  `Rando.cpp GetItemLocationHintName`'s COMBO_BUILD branch resolves). `SECOND_GS_MESSAGE` reports only
  in the paid-and-shown branch. `DmStk.cpp`'s Skull Kid taunt now resolves the Oath-to-Order location
  inside the branch that actually has a `{{location}}` placeholder — resolving it for the taunt marked
  the hint read without the player ever seeing it. The out-param changes no draw logic and consumes no RNG, so the stone
  draw stays byte-identical.
- `comboui.dll` `ComboUI_SetHintTrackerData(int slot, const char* hintsJson, const char* readStateJson)`
  — pushed at `Combo_OnOOTSaveInit` (after bake) and `Combo_OnOOTSaveLoad`, and re-pushed after every
  reveal that actually inserted. Push-only; there is no comboui -> launcher direction, so manual
  mark-read from the UI is a later phase. comboui copies both strings under a small mutex (the launcher
  reuses its buffers and the reveal path runs on the reporting game's thread) and re-parses lazily on
  the draw thread via a dirty flag; corrupt JSON degrades to "no seed loaded".

**Shared hint resolver.** `SOH_ApplyComboHints`' resolution loop was extracted into
`Combo_WalkComboHints(hints, isTaken, emit, ...)`, used by two callers. Apply runs it with `isTaken =
ctx->GetHint(rh)->IsEnabled()` and records `RandomizerHint -> checkName` as it goes; the lazy replay
(`Combo_EnsureHintKeyMap`) runs it with a claimed-set predicate over the pushed blob's hints slice.
**The replay is the path that actually serves every real flow**: it is keyed on `OOT_ForeignMapGen()`,
and `SOH_LoadComboRando` bumps that generation unconditionally after apply, so the first reveal of a
session always rebuilds from the blob. Apply-side recording is only a narrow safety net for a process
where the blob was never pushed. That makes the two walks staying one function load-bearing, not
belt-and-braces: the sentinel (`__STONE__n`/`__TRIAL__…`/`__JUNK__n`) to physical-stone mapping
depends on the claiming order. Both callers build into a local map and commit (map + generation stamp)
only past a successful walk, so a throw logs and retries at the next reveal instead of latching an
empty map. Worst case a wrong entry is marked read.

**Native OOT Hint Tracker suppressed.** `"Hint Tracker"` is gone from the OOT per-game tab's rando
allow-list (only Entrance Tracker remains), and `ComboUI_Register` forces
`gOpenWindows.HintTracker`/`…Settings` to 0 and `Hide()`s both windows via the Gui map — a config that
persisted `HintTracker=1` would otherwise keep showing a window with no reachable settings and no
combo hint content. This closes the `docs/merges/2026-07-13.md` follow-up for that window pair.

**New CVars:** `gCombo.HintTracker.{Enabled, WindowType, OnlyPaused, ShowUnrevealed, ShowJunk,
HideRead}`. Unread entries render as `???` unless ShowUnrevealed; the search box only matches text the
player is allowed to see.

**Residuals:** MM's plain-text recomposition for a native stone hint may diverge cosmetically from the
formatted in-game string (colors/line breaks are stripped); MM-native NPC hints outside the combo
`itemLocations` path are not reported; there is no manual mark-read.

## Randomize cosmetics on combo generation + cross-game sync (#169) (2026-08-21)

**Why:** both games offer "randomize all cosmetics when a randomizer seed is generated"
(`gCosmetics.RandomizeCosmeticsGenModes` = On Rando Gen Only; MM's `gCosmetics.RandomizeOnSeedGen`),
but combo owns generation and never reaches either game's vanilla fire site, so neither hook ran. The
same gap silently disabled both Audio Editors' "randomize all on rando gen" — they consume the same
two hooks, and they are the only other consumers, so firing the hooks fixes them too.

**Vendored deltas (all inside existing combo-only functions):**

- `soh/soh/OTRGlobals.cpp` — `SOH_ApplyRandoPlacements` now calls `ctx->SetSeed(sComboRandoSeed)` when
  the launcher supplied a seed. Combo bypasses `Playthrough_Init`/spoiler-load, the only vanilla
  `SetSeed` sites, so the ctx seed sat at 0 and every seed-derived feature degenerated: save
  `finalSeed` was always 0, Anchor's roster seed-mismatch check compared 0 to 0, and the in-game
  seeded derivations (EnemyRandomizer, ExtraTraps, MirroredWorld, Audio) were not per-seed at all.
  Both the fresh-gen and the reload path call `SOH_SetComboRandoSeed(masterSeed)` before the apply, so
  generator and reloader agree; the u64→u32 truncation is consistent across clients.
- `soh/soh/OTRGlobals.cpp` — new export `SOH_FireGenerationCompleteHooks`, an RM-scoped
  `ExecuteHooks<OnGenerationCompletion>()` (same `CrossRMRegistry::Get("oot")` pattern as
  `SOH_MenuApplyCVarChange`; the cosmetic consumers patch OOT gfx). Vanilla fires this from the rando
  worker thread — we fire from the main thread, which is strictly safer. The `ExecuteHooks` call is
  wrapped in `try`/`catch(...)` with `SPDLOG_ERROR`, like the MM side: subscribers reach `std::map::at`
  and allocate, and a throw must not unwind across the C ABI into `Ship2Ship.exe`.
- `soh/soh/Enhancements/cosmetics/CosmeticsEditor.cpp` and `soh/soh/Enhancements/audio/AudioEditor.cpp` —
  both seeded branches (`RandomizeColor`, `RandomizeGroup`) fold in the `Rando::Context` seed in one
  strictly degenerate case: `!IS_RANDO && fileCreatedAt == 0`. Vanilla seeds from
  `IS_RANDO ? GetSeed() : fileCreatedAt`, but combo fires the gen roll at file select where `IS_RANDO`
  is false and no file is loaded, so both terms are 0 and every seed would get the *same* palette and
  the *same* audio shuffle. With the `SetSeed` above in place the rolls are genuinely seed-derived and
  reproduce identically on the generator and on every recipient. Vanilla is bit-for-bit unchanged in
  every other case (any real save has a nonzero `fileCreatedAt`).
- `mm/2s2h/BenPort.cpp` — `MM_InitRandoSaveFile` now fires `ExecuteHooks<OnRandoSeedGeneration>()`,
  mirroring `OnFileCreate.cpp`'s tail (that function re-implements `OnFileCreate`'s body and had omitted
  only this line). Deliberately placed *after* the placement `try`/`catch` and inside its own
  `try`/`catch`: a throwing cosmetic/audio subscriber must not send the catch path off to rebuild the
  slot as a placement-less vanilla save. `MM_InitRandoSaveFile` intentionally re-implements
  `OnFileCreate`'s tail rather than calling it, so it must be re-audited whenever upstream changes
  `OnFileCreate`; a shared-helper refactor was considered and declined precisely because the hook fire
  has to sit outside the try/catch.
- `mm/2s2h/Enhancements/Audio/AudioEditor.cpp` — `ReplayCurrentBGM` early-returns on
  `NA_BGM_DISABLED`. MM's audio randomize-on-gen subscriber now runs while MM is dormant (combo fires
  the hook during OOT's save init), where the active seq id is `0xFFFF`; the queued
  `SEQCMD_PLAY_SEQUENCE` would index `gSequenceMap[0xFFFF]` and crash on MM's first frame after a
  portal. Replaying a disabled BGM is meaningless in vanilla too, so the guard is behavior-neutral there.

**Where combo fires them.** OOT: end of `Combo_FinalizeGenerate`, after `SOH_ApplyComboHints` and
before the pending-settings bookkeeping. Also on the seed-**reload** path (`Combo_OnReloadRequest`,
after the placement apply + seed hash): a client that merely loads a shared seed never runs
`Combo_FinalizeGenerate`, so without this its OOT colors would never roll at all. Since the roll is
seed-derived, the recipient reproduces the generator's colors exactly. MM: inside
`MM_InitRandoSaveFile`, i.e. per rando save-file creation (fresh or reloaded seed) — exactly vanilla
MM's semantics.

**Once per seed, per machine.** The reload path runs on *every* boot (silent auto-load re-applies the
remembered seed), so an unconditional fire there would re-roll on each launch and wipe cosmetic/audio
edits the user made by hand. A persisted latch CVar (`gCombo.Rando.GenRollSeed`, a comma-separated list
of master seeds as hex strings — the int CVar store is 32-bit) makes the roll happen once per seed:
`ComboUI_ClaimGenRollSeed` returns 1 (and appends the seed) only when the seed is not already in the
list, and `Combo_FireGenRollHooksOnce` fires on that. The list keeps the **last 8** seeds, not one slot:
with a single slot, playing seed A, then B, then A again would re-roll A over the user's manual edits.
Beyond 8 the oldest entry is pruned, so a very long rotation can cost one extra roll — the failure mode
is a re-roll, never a lost seed. A claim also only happens when a subscriber is actually **enabled** to
roll (OOT cosmetics mode == `RANDOMIZE_ON_RANDO_GEN_ONLY`, or `gAudioEditor.RandomizeAudioGenModes` ==
the same); otherwise the default config's every-boot auto-load would silently burn each seed and turning
the options on mid-seed would do nothing. A fresh generation passes `force=true`: it claims the seed
(so subsequent loads leave manual edits alone) but fires regardless, which is vanilla's unconditional
gen-only semantics. The fire is deliberately **not** coupled to the cosmetics sync gate — each hook
subscriber gates on its own CVars, and a recipient who wants audio randomization but not cosmetic sync
must still get its roll. `Combo_OnOOTSaveInit` calls the same helper just before the sync when the sync
gate passes, which is what makes enabling the options plus sync mid-seed roll and sync fresh colors on
the next file creation.

**Sync Randomized Cosmetics** (`gCombo.Rando.SyncCosmetics`, default off, combo settings panel).
`combo/gui/ComboCosmeticsSync.cpp` copies OOT's colors onto MM's semantically-shared elements after
`MM_InitRandoSaveFile` returns 0 — MM has just rolled its own, so this overwrites it. OOT is the source
of truth because its roll is seed-derived and MM's is not. It lives in comboui (not the launcher exe)
because comboui already links libultraship, so the CVar API is called directly instead of through a
hand-cast `Combo_ResolveSym` shim; the launcher drives it through three exports,
`ComboUI_SyncRandomizedCosmetics`, `ComboUI_CosmeticsSyncGateEnabled` (one predicate, so the gate's CVar
reads are never duplicated) and `ComboUI_ClaimGenRollSeed` (the latch above). The CVar store is one
shared instance across the exe and every DLL (shared `libultraship.dll`), so this is plain CVar
reads/writes with no IPC. MM's `MM_MenuApplyCVarChange` comes from `ComboMenuModel`'s cached resolver,
which retries until `2ship.dll` is loaded.

- **Gate:** sync on AND OOT mode == `RANDOMIZE_ON_RANDO_GEN_ONLY` AND MM's `RandomizeOnSeedGen` == 1.
  The File-Load modes deliberately don't count — they re-roll OOT *after* the sync and would drift the
  games apart again. The UI note says so.
- **Keys:** OOT `gCosmetics.<Id>.{Value,Changed,Locked,Rainbow}` vs MM `gCosmetic.<Id>.{Color,Changed,
  Locked,Rainbow}`. The singular MM prefix is what keeps the two games' cosmetic keys from colliding —
  do not "fix" it.
- **Per-pair gate:** copy only when OOT `.Changed`==1 && MM `.Changed`==1 && MM `.Locked`==0. That covers
  OOT's *advanced* rows (not randomized unless AdvancedMode, so they simply don't fire and MM keeps its
  own color), MM's suppressed options (custom model override → randomize skipped → `Changed` stays 0),
  and MM rows the user locked. A **locked OOT** row is deliberately still copied: it is a color the user
  pinned, and sync's job is to make MM match it.
- **Copy:** OOT RGB via `CVarGetColor24` with alpha 255 — every mapped MM option is `supportsAlpha=false`
  and MM's draw path takes alpha from the caller, never from the CVar — plus `.Changed`=1, `.Rainbow`=0,
  then `MM_MenuApplyCVarChange` on each written key, mirroring MM's own `CosmeticEditorRefreshElement`.
  A **rainbow** OOT source has no fixed color to copy, so MM gets `.Rainbow`=1 instead and both keep
  cycling (reachable when the user turned rainbow on for an *advanced* row, which the gen roll then never
  overwrites).
- **Drift tripwire:** each pair carries an `ootAdvanced` flag. When a non-advanced pair copies nothing
  and its OOT row has neither `.Changed` nor `.Locked` (read with a `-1` sentinel), the id no longer
  exists upstream — logged as a warning naming the pair. The warnings only fire when the run copied at
  least one *other* pair: an upstream rename kills one mapping while the rest still copy, whereas an OOT
  "Reset All" or a run where no roll happened kills all 16 non-advanced pairs and must stay silent.
  Cheap, non-fatal, and the only signal we get that an upstream rename has silently broken a mapping.

**Residuals:**

- OOT's *advanced* rows are not rolled for default users, so their MM counterparts keep their own random
  color. That includes the three arrow **Secondary** colors — a default user can get two-tone arrow
  mismatches (OOT rolls the primaries only; MM's secondaries keep their independent roll). The spin
  attack pairs are unaffected: OOT derives its advanced Primaries from the non-advanced Secondary roll.
- Link's tunic is mapped Kokiri → all four MM forms on purpose. OOT's Goron/Zora tunic rolls are
  equipment colors with no MM equivalent and are intentionally not mirrored.
- `ctx->SetSeed` means OOT saves created from this version on persist a real `finalSeed`, while saves
  made before it carry 0. Per project policy save compatibility across versions is not required, so
  `COMBO_RELEASE_VERSION` is unchanged; the practical effect is that a pre-existing save and a new one
  disagree on seeded features and can report an Anchor seed mismatch against each other.
- The fire is the whole `OnGenerationCompletion` hook, so it also rolls OOT's Audio Editor "randomize
  all on rando gen" (the hook's only other subscriber). That is intended — the same combo gap had
  silently disabled it too.
- The sync itself only ever runs from `Combo_OnOOTSaveInit`, so a seed loaded but never started keeps
  MM's own colors until a slot is created.
- A hand-edited seed file with no `masterSeed` key falls back to 0 consistently on every path (latch,
  `SOH_SetComboRandoSeed`, the rolls), so all such seeds share one palette and one audio shuffle — the
  pre-existing behavior of `SOH_SetComboRandoSeed(0)`, not a new deviation.

## NPC item hints resolve cross-placed items (2026-09-02)

**Why:** a player's Greg hint (Treasure Chest Shop owner) said the rupee was "somewhere in an Isolated
Place"; Greg was in a Snowhead Temple pot. Native `CreateStaticHintFromData` (hints.cpp) resolves each
static hint's target item through `FindItemsAndMarkHinted`, which searches only `ctx->allLocations`
(OOT's own checks). An item cross-placed into MM comes back `RC_UNKNOWN_CHECK`, whose empty area set
is stored as `RA_NONE`, and `StaticData::areaNames[RA_NONE]` is `RHT_ISOLATED_PLACE`. The same path
covered every area-type NPC hint with a target item: Sheik's Light Arrows, the six boss-door hints,
Dampé's diary (hookshot), Greg, Saria (magic meter), Mido (Kokiri Sword) and the fishing pond owner.

- `combo/rando/CrossHints.h` — new block after the Ganondorf hint composes those 12 hints from the
  two-game placement list via the existing `itemAreaText` (Link's Pocket -> `RHT_YOUR_POCKET` for the
  rows native flags `yourPocket`). Each is emitted as `"__STATIC__<RandomizerHint>"` with `type:
  "static"`, one message per native `hintKeys` entry (Saria gets talk + song). The hinted check is
  reserved in `usedCheckKeys`, mirroring native's `SetHintAccesible` (static hints are created before
  stone/always hints natively, so stones never re-target them). An item in no check at all (starting
  item, category not shuffled) is skipped and native fills the slot as before. These templates have no
  clarity variants, so the block draws nothing from the RNG — existing seeds regenerate with identical
  stone picks.
- `soh/soh/OTRGlobals.cpp` — `SOH_DumpRandoHintData` exports the seven NPC hint options
  (`sheikLaHint`, `bossKeyHint`, `dampesDiaryHint`, `gregHint`, `sariaHint`, `midoHint`,
  `fishingPoleHint`); `Combo_IsUsedHintTemplate` allows the eight templates; `Combo_WalkComboHints`
  maps the sentinel back to its `RandomizerHint` (checked BEFORE the generic `__` branch, which would
  otherwise burn a gossip-stone slot on it). Native `CreateStaticHints()` then self-skips the enabled
  key.
- `soh/soh/Enhancements/randomizer/hint.cpp` — `GetHintMessage` re-stamps a MESSAGE-type Saria hint's
  slot 1 as `TEXTBOX_TYPE_BLUE` (native's `RHT_SARIA_SONG_HINT` box type; the payload and the save
  carry text only). Placed in the reader, not the apply walk, for the same reason as the last-message
  fallback above it: `LoadRandomizer` rebuilds hints from the save arrays after the walk.
- `combo/gui/ComboHintTracker.cpp` — new "NPC Item Hints" group, labelled by speaker.

**Behavior change for OOT-placed targets too:** these hints are now composed by combo for every seed
with the option on, not only cross-placed ones, so their area names follow the composer's conventions
(English in all three languages, clear area name regardless of the obscure/ambiguous area-name pool
native's `NamesChosen` draws from). Progressive items (hookshot, magic) hint the first copy in
placement order, as native hinted the first copy in `allLocations` order — either copy is a valid
target for both.

## Foreign progressive models froze one tier too late (2026-09-04)

`24d328af3` (#88) made a foreign progressive item draw the tier it actually grants instead of its
static tier-1 model, by resolving through `Rando::ConvertItem` / `Item::GetGIEntry` and marking the
recipe `stateDependent` — which makes both draw caches re-resolve it **every frame**.

That is right while the item is only being *previewed* (lying in the world, on a shop shelf), but the
cross-grant fires **mid-presentation**: `OOT_DeliverForeign` runs from `Randomizer_Item_Give` while
the item is still held up, and MM's foreign branch cross-delivers from inside the `giveItem` lambda.
The grant moves the other game's dormant save, so the next frame resolves one tier higher — picking
up MM's Progressive Bow in OOT drew a Bow for one frame, then a Large Quiver. Every progressive, both
directions, plus the MM foreign shop shelf (which keeps drawing until `boughtFunc` blanks it).

MM's own **native** items never had this: `CheckQueue` converts once before the give and latches the
concrete id into `CUSTOM_ITEM_PARAM`. The foreign path had no equivalent because its recipe is keyed
by *check*, not by a stored resolved item.

**Fix — a grant-time latch.** Both foreign caches gained a second entry point
(`ComboLatchForeignDraw` / `ComboLatchForeignDrawOOT`) that resolves the recipe once, immediately
before the grant, and stores it with `stateDependent = false`. The three function-local statics moved
into a `ComboForeignDrawCache{,OOT}` struct + accessor so the resolver and the latch share one
slot/generation sweep. The OOT latch re-adopts the generation after a successful fill, because
`OOT_LookupForeign` can bump it from inside that fill (`OOT_GetForeignCategory` does the same);
MM needs no equivalent — `ComboRandoGen()` is only ever bumped by `MM_LoadComboRando`. Vendored seams are thin wrappers: `Randomizer_LatchComboForeign` (draw.cpp,
`int32_t` because `RandomizerCheck` isn't in `draw.h`'s scope) and `Rando::LatchComboForeign`
(DrawItem.cpp). Call sites: `OOT_DeliverForeign`, `CheckQueue`'s foreign branch, `EnGirlA_RandoBuyFunc`.

**Why clearing the flag beats a separate `latched` field:** the resolver returns at the cache-hit gate
*before* reaching the fill, so a mid-presentation `NotReady` can no longer `erase` the latch and an
`Unknown` can no longer overwrite it with `ok=false`. Both hazards become structurally unreachable.

**Placement traps.**
- OOT: the latch goes *after* the `fi` lookup, not at the top of `OOT_DeliverForeign` —
  `OOT_LookupForeign` can lazily build the map and bump `OOT_ForeignMapGen()`, which would sweep the
  latch straight back out. (`OOT_GetForeignCategory` documents the same hazard.)
- MM: gated on `!wasObtained`, so a Song-of-Time re-presentation — which grants nothing — keeps
  showing the tier the check actually gave instead of live-resolving one it will never grant. That
  guarantee is session-scoped: any cache sweep (below) drops it and the re-presentation goes live again.
- Neither trap branch latches: a foreign trap fires on the finder and touches only that game's save.
- `info.animOk` recipes are skipped. No item in either anim class is progressive, so the skip is a
  no-op on the OOT host (MM's stray fairies / souls / minifrogs never set `stateDependent` at all),
  and on the MM host it preserves the one real anim state-dependence: the `SimplerBossSoulModels` CVar,
  which a grant never moves and which must keep tracking a mid-session toggle.

**Failure-path invariant:** any non-`Ok` resolution at latch time writes nothing and erases nothing.
The entry keeps `stateDependent == true`, the draw resumes live per-frame re-resolution, and the worst
case is exactly the pre-fix behaviour. The latch never sentinels a check and never negative-caches —
the resolver's `erase`/`ok=false` are correct *for a draw* (something must be on screen this frame),
but the latch isn't drawing, so it has no licence to poison a check for the rest of the slot.

**Latch lifetime:** cleared by save-slot change, foreign-map generation change, save reload/seed
rebake (both go through the first two), and re-latching on a later grant. Deliberately *not* cleared
when the presentation ends — a frame-gap heuristic would reintroduce the bug on any frame the held-up
item isn't submitted (fade, pause, textbox-only phase).

**Residual:** the *name* alongside is static (`fi->displayName` both directions) and never re-resolved,
so an OOT player now sees the correct Bow model under "You found Progressive Bow!". Resolving the text
to the granted tier needs a new cross-game name ABI, and every other `displayName` consumer (check
tracker, hints, merchant text, MM shop descriptions) must keep the generic name or it leaks
progression. Separate follow-up.

## Cross-game teleport songs: Song of Soaring in OOT, OOT warp songs in MM

**Why:** OoTMM's `songSoaringOot` / `songMinuetMm`..`songPreludeMm`. MM's Song of Soaring played in Hyrule
opens Termina's owl map and switches to the chosen statue; an OOT warp song played in Termina switches to
that warp pad. Opt-in seed settings: OOT `RSK_SONG_OF_SOARING_OOT`, MM `RO_SHUFFLE_SONG_WARP_SONGS`.

- **Handoff.** `Combo_RequestCrossSwitch(entrance)` stages an arrival entrance; the launcher drains it
  (`SOH_/MM_GetPendingCrossTarget`) and pushes it (`SOH_/MM_SetTargetEntrance`) before the other game's
  boot/resume. Only portal-kind returns apply it. Debug: `combo_warp_mm` / `combo_warp_oot`.
- **OOT warp songs in MM (vendored, guarded).** `OCARINA_SONG_MINUET..PRELUDE` = 24..29 in `z64ocarina.h`,
  rows in `code_8019AF00.c`, `z_message.c` gate/fanfare/name-box changes; items are
  `RANDO_INF_OBTAINED_SONG_*`. Behavior in `mm/2s2h/Rando/MiscBehavior/WarpSongs.cpp`.
- **Song of Soaring in OOT.** `RG_SONG_OF_SOARING` / `RAND_INF_HAS_SONG_OF_SOARING`; chooser and
  recognition in `soh/soh/Enhancements/combo/ComboOwlWarp.cpp`, owl flags read from MM through the launcher.
- **Shared.** Seven `SharedItems.h` rows (`SF_SONG_OF_SOARING`, `SF_MINUET_OF_FOREST`..); the six warp rows
  share one CVar. Needs both games' features on, otherwise the family is skipped.
- **Logic.** `combo/rando/CrossWarpLogic.h`: each oracle exports `GetCrossOut` and the fill feeds it to the
  other as `@combo:*` pseudo-owned names. OOT root warp exits accept `Logic::ComboCrossWarp(n)`; MM owl
  exits accept `CAN_SOAR_TO_OWL`. Standalone single-game generation ignores the songs.
- **Spoiler tags.** `SuffixCrossGameItems` tags the seven song names "(OOT)"/"(MM)" only when the guest
  game's copy is on (any name of the song's group in its pool, fixed or starting items). The usual rule
  reads each game's full item table, which holds all seven songs every seed, so every seed got tagged.
  Gap: MM starting with all six warp songs leaves no trace in its dump, so they stay untagged. Harmless,
  since MM then has no warp-song placement to confuse.

## Cross-placed MM junk is baked at generation (2026-09-07)

A foreign MM junk check used to give three different answers. The grant forced a Red Rupee
(`mm/2s2h/BenPort.cpp`, `MM_GrantCrossItem`); the model called `Rando::CurrentJunkItem()` with no
check id (`combo/menu/ComboItemDrawMM.h`), so every foreign junk check in a seed drew the same item;
and the text read "Junk (MM)".

It can't be fixed by passing a check id through. `CurrentJunkItem(checkId)` seeds on
`MM_finalSeed + randoCheckId` (`mm/2s2h/Rando/ConvertItem.cpp`), and a cross-placed item has no MM
check id — the check lives in OOT, and `DeliverCrossItem` carries the OOT check *name*. The default
mode also mixes in `gameplayFrames / 30`, and `gPlayState` is null while MM is dormant (combo pins
`frames = 0`), so cross junk could never rotate visually either.

**Fix:** resolve it once at generation. `CrossWorldCombinedFill` rewrites `p.item.name` for any MM
junk placeholder landing in an OOT check, before the spoiler, the placements and the oracle commit
all read it — so those three can't disagree. Downstream everything then sees an ordinary named item.

**Details that matter:**
- Candidates come from MM's **own** rotation set, exposed as `junkPool` in `MM_Dump` via
  `Rando::ComboJunkPool()` — not derived from the dump's `pool[]`. Deriving it looked cheaper but let
  three unsafe items through: `RI_NONE` ("literally nothing", `RITYPE_JUNK`, the vanilla item of 179
  pot/crate checks) would have granted nothing at all and slipped past the Red Rupee fallback because
  `ConvertItem` passes it through; and the singular `RI_DEKU_STICK`/`RI_DEKU_NUT` are item ids 0x08 and
  0x09, i.e. real inventory slots that MM's logic gates on all over `Logic.h`. MM's own list carries
  the inert `*_5` variants (0x8B/0x8D) instead, drops `RI_NONE`, and omits Huge/Silver Rupee.
- MM picks uniformly from that list too (`obtainableJunkItems[Ship_Random(0, size)]`), so sampling it
  uniformly matches MM's distribution rather than the pool's frequencies.
- An older 2ship.dll emits no `junkPool`, so the bake no-ops and logs how many placements it skipped.
  Those seeds keep the old placeholder behaviour.
- Candidates are sorted and de-duplicated, and the pick uses its own RNG stream seeded per check
  (`masterSeed << 32 ^ CwHashName(checkName) ^ 0x4A554E4B`). It never draws from the fill's `rng`, so
  same-seed output stays byte-identical, and per-check seeding makes it independent of placement
  order. Same rule the trap disguises and cross-hints already follow.
- MM-only and one-directional: OOT pads with concrete items (`GetJunkItem`), so it has no junk
  placeholder. MM junk in MM checks is untouched and still rotates at pickup.
- Junk display names keep the `" (MM)"`/`" (OOT)"` suffix. Dropping it for junk was tried and reverted:
  a bare "10 Arrows" in OOT that is really MM's grants no OOT ammo, and the suffix is the only thing
  that tells the player why. It matters most for the ammo and refill entries, which look native.
- The `RI_JUNK -> RI_RUPEE_RED` line in `MM_GrantCrossItem` stays as a fallback: an older seed or a
  hand-written plando row can still name the placeholder, and the plando writer round-trips
  `itemName` verbatim.

**Accepted behaviour change:** `Rando::CurrentJunkItem` additionally filters by MM's live
obtainability (don't hand out arrows with no bow). Generation can't do that, so the pick is unfiltered
and may be an item the player can't use yet — low-value but harmless, and the same class of item MM
would have offered. Seeds generated before this change keep their old behaviour.

**Two consequences worth knowing:**
- The playthrough pare-down, the sphere log and cross-hint requiredness all replay the *baked* spoiler,
  so they now credit a real junk item where the fill validated a no-op placeholder. Every candidate is
  non-advancement and inert in the oracle, so the fill's beatability guarantee holds — but this is why
  the candidate set has to stay free of anything that lands in an inventory slot.
- The oracle commit now skips foreign placements entirely. It previously fed the *other* game's item
  name to a game's `PlaceItem`, which harmlessly missed the name lookup for "Junk" — but a baked name
  like "Blue Rupee" exists in OOT too, so it would have placed the wrong native item at that check.

**Follow-up — resolved tier name.** `CwItemDrawInfo` gained an appended `resolvedName` field, set by a
producer only when a progressive placeholder actually converted to a tier (MM after the junk/trap
indirection, so a maxed progressive that fell to junk names the junk item; OOT via a defaulted
out-param on `Item::GetGIEntry`, see below). Each consumer cache copies it alongside the model and
exposes two accessors: `ComboForeignLatchedName{,OOT}` (frozen — NULL unless the entry is latched
with a non-empty name, so a pickup can never show the next tier) and `ComboForeignLiveName{,OOT}` (runs
the per-frame resolver, for previews). `ShownForeignName` in `CrossForeign.h` tags the resolved name
with the same `(MM)`/`(OOT)` suffix as `displayName`, or falls back to `displayName` when there is no
name. Pickup text (OOT textbox/toast, MM textbox/toast) uses the latched accessor; shop/merchant/scrub
previews use the live one. Everything else (trackers, hints, MM's other ~15 `GetItemName` callers)
stays generic by construction: MM's `GetItemName` gained a defaulted `livePreview` parameter, opted
into only at the purchase-preview call sites, so a hint feeder that reuses the same function can never
leak a live tier into persisted hint text.

**`Item::GetGIEntry` out-param (COMBO_BUILD-guarded deviation):** the vanilla signature returns
`std::shared_ptr<GetItemEntry>`; the resolved `RandomizerGet` it computes for a progressive tier is a
local (`actual`) never exposed. Combo appends a defaulted `RandomizerGet* actualOut = nullptr` and
writes it once, right before the final `return`, only when the progressive branch actually resolved
(the two earlier returns — non-progressive `giEntry`, and `actual == RG_NONE` falling back to
`giEntry` — leave `*actualOut` untouched at the caller's default). All 17 existing callers are
unaffected. Rejected: a combo-owned reverse `(modIndex, getItemId) -> RandomizerGet` map — real
collisions exist (`GI_BRACELET` is both `RG_GORONS_BRACELET` and `RG_POWER_BRACELET`; `GI_SCALE_SILVER`
is shared by four different RGs; the stick/nut capacity GIs are shared with the bag items).

## Shared Items (OoTMM-style) — combo-owned feature (2026-09-10)

A new Combo menu section ("Shared Items", 17 toggles: Bows, Bomb Bags, Bombchu Bags, Magic, Wallets,
Hookshot, Fire/Ice/Light Arrows, Lens of Truth, Epona's Song, Song of Storms, Goron/Zora/Keaton/Bunny/
Truth masks). Design: OOT keeps the family's pool copies, MM's are trimmed at generation, and a
runtime ABI reconciles tiers in both directions — a shared item found in MM is simply a foreign OOT
item, reusing every existing piece (foreign sentinels, #201 model latch, #202 resolved name, cross-grant
exports, Anchor packets) unchanged. Table + mask helpers: `combo/rando/SharedItems.h` (new, header-only,
`namespace ComboRando`, compiled into soh.dll/2ship.dll/comborando/exe like `CrossWorldRando.h`).

**CVars:** `gCombo.Rando.Shared.<Family>` (menu-authored, one per family — see the table's `cvar` field).
**Spoiler key:** top-level `sharedItems: ["bows", ...]` (effective mask — a family with zero OOT copies
in the pool is left alone and not listed, even if requested). Absent key = mask 0 = feature off (old
seeds unaffected; no save-format change, no `COMBO_RELEASE_VERSION` bump, spoiler `version` stays 1).

**Skip rule:** a mask family whose OOT pool holds none of `ootName` AND that OOT does not start with is
skipped with a log line — sound, MM keeps its native copies. A family OOT *starts* with stays effective:
MM's copies are trimmed and MM owns them from the start (`sharedStartingMm` in the spoiler). Masks additionally require OOT's Mask Quest = Shuffle (checked via a new
`accessibility.maskQuestShuffle` dump field, `OTRGlobals.cpp`); otherwise skipped with a log line + a
menu footer note. A family whose OOT copies exist but whose MM name doesn't match anything in MM's
pool (a future name drift) also logs and is left out of the effective mask, rather than failing
generation — this exact bug shipped twice during implementation (Magic, Hookshot) and was caught by
the headless smoke test, not by inspection.

**Known gap:** the trim only counts `advItems`/`lockedPlacements`; it does not scan MM's own
confined/fixed pre-placements for `mmName`. None of the 16 first-cut families are ever
confined-placed in practice (masks route through trade slots, not confinement), so this is inert
today — flagged here so a future family addition checks it.

**Wallet special case:** OOT's optional Child Wallet tier has no MM equivalent, so a shared wallet pool
would be ambiguous (3 copies = child+adult+giant, or adult+giant+tycoon?). When Shared Wallets is on,
`Context::FinalizeSettings` (`soh/soh/Enhancements/randomizer/settings.cpp`, same `#ifdef COMBO_BUILD`
seam as the #135 forces) forces `RSK_SHUFFLE_CHILD_WALLET` off, reading `gComboSharedMask` — pushed by
`SOH_SetComboSharedItems(mask)` before every dump and on reload, mirroring `SOH_SetComboStartingGame`.

**Runtime ABI (C-ABI, canonical `extern "C" __declspec(dllexport)`, try/catch inside):**
`SOH_/MM_GetSharedTier(family)`, `SOH_/MM_RaiseSharedTier(family, tier)`, `SOH_/MM_SetSharedChangedCb`,
`SOH_/MM_SetSharedTickCb`, `SOH_SetComboSharedItems`/`SOH_ReadComboSharedCVars` (OOT-only — MM has no
gen-time setting keyed on the mask). `SOH_GetSharedTier`'s magic case reads `isMagicAcquired +
isDoubleMagicAcquired`, **never `magicLevel`** (a HUD-tick value, reset to 0 on load, never advanced
while dormant — the exact trap the side-fix below closes). `SOH_RaiseSharedTier` resolves a **concrete**
RG per tier (`RG_FAIRY_BOW`/`RG_BIG_QUIVER`/..., `RG_MAGIC_SINGLE`/`RG_MAGIC_DOUBLE`, etc.) and grants via
the existing `Combo_GrantResolvedOOT` — never the progressive resolver (`Combo_SOH_Rando_Reset` rebinds
`Logic::mSaveContext` to a scratch save, so that resolver's magic branch reads a frozen `magicLevel`).
`MM_RaiseSharedTier` uses `Rando::ConvertItem(RI_PROGRESSIVE_*)` (default `RC_UNKNOWN` check id is safe —
none of these families gate on `hasObtainedCheck`) and clamps to the family's `mmTierCap`; `RI_JUNK`
means "stop", never "substitute".

**Pokes (vendored, guarded, one-to-three lines each — the five deviations this feature adds):**
- `soh/soh/Enhancements/randomizer/settings.cpp` — the wallet force above.
- `soh/soh/Network/Anchor/Packets/GiveItem.cpp` — `gComboSuppressAnchorSend` check at the top of
  `SendPacket_GiveItem`, so a local `SOH_RaiseSharedTier` grant doesn't broadcast a teammate toast for
  the player's own reconcile (set/cleared by `SOH_RaiseSharedTier` around the grant).
- `mm/2s2h/Rando/GiveItem.cpp` — one poke after the switch (single exit), mirroring the #136 poke.
- `soh/soh/Network/Anchor/Packets/UpdateTeamState.cpp` and `mm/2s2h/Network/Anchor/MMAnchor.cpp` — one
  poke each beside the existing #136 Triforce poke (the inventory-union merge bypasses grants).

OOT's own poke is an always-on `OnItemReceive` + `OnGameFrameUpdate` hook registered in `InitOTR`'s
existing combo-owned block (no vendored edit needed there); MM's per-frame tick is `OnGameStateUpdate`,
also always-on — **`PumpDormant` is Anchor-gated** (OOT under `isConnected`, MM under `isActive`) and
cannot be reused as the drain path.

**Launcher (`combo/ComboShip.cpp`):** `Combo_OnSharedChanged(game, fileNum)` rejects `fileNum == 0xFF`
(file-select) and only ever sets `g_sharedReconcilePending = true` — **deferred, never inline** (a raise
into the *active* game from inside its own give lambda would be re-entrant). `Combo_SharedTick()` (the
tick-cb target) drains it when pending **and** both saves are resident
(`g_MmSaveInMemorySlot == g_comboCompletionSlot`): clears pending first, then `Combo_SharedReconcileNow()`
raises the lower side of every effective family to `max(oot, mm)`. The pokes the raises' own gives fire
are ignored while it runs (`g_sharedReconcileRunning`); a pass that moved a tier re-arms pending itself, and
the next tick finds equality and no-ops — convergence takes two frames, expected. A pass that moved nothing
(a capped side, or a give that can't land) doesn't re-arm, so it is retried on the next real pickup or load,
not every frame. Full
reconcile also runs at OOT slot bind (`Combo_OnOOTSaveLoad`, both branches) and right after
`MM_InitRandoSaveFile` in `Combo_OnOOTSaveInit` (closes the accepted under-approximation: OOT's
*starting* copies aren't mirrored into the MM oracle's base state at gen time, so the runtime reconcile
grants them for real at save creation).

**Failure-path invariant:** for every effective family, after any drained reconcile,
`ootTier == mmTier == max(before)` unless a side is capped (MM Tycoon Wallet not shuffled, OOT child
trade slot occupied — the RandoInf flag still counts). A lost pending flag, a crash before persist, or a
capped raise leaves `min(o,m) < max(o,m)`; the next pickup, slot bind, or Anchor merge re-runs the same
idempotent reconcile and closes the gap. No junk is ever substituted, no seed state is mutated, no
refusal/repair on old saves.

**Naming (decision: no game suffix on shared families):** `combo/rando/CrossForeign.h` is the single
suffix source. `SuffixCrossGameItems` gained an `untagged` set parameter (built by
`SharedUntaggedNames(mask)` — both games' pool name for every effective family) erased from the
collision set before tagging. `BuildForeignArray` gained a `sharedMask` parameter: an OOT foreign marker
whose `itemName` is an effective family's `ootName` gets `"shared": true` and skips the suffix on
`displayName`/`fakeDisplayName`/`fakeTrickName` alike (a disguise *as* a shared item is also untagged).
`ForeignItem::shared` (parsed from the spoiler, absent = false) makes `ShownForeignName` return the bare
resolved name instead of appending `GameSuffix`. Old seeds: `shared` absent everywhere → tagged exactly
as before.

**Bombchu Bag family (2026-09-13, split out of Bomb Bag):** MM's own Bomb Bag semantics grant Bombchu
access (`INV_CONTENT(ITEM_BOMBCHU)`), leaking chus into MM whenever *any* Bomb Bag family is shared. New
`SharedFamilyDef` fields `mmHasItem` (false = no MM pool copy, no trim, no oracle mirror — the family's
`mmName` is `""`) and `ootToMmOnly` (true = one-way; MM's only tier signal, `INV_CONTENT(ITEM_BOMBCHU)`,
is also set by vanilla ammo, so a two-way reconcile would hand OOT a free bag off a junk chest) model
this: `SF_BOMBCHU_BAG` mirrors OOT's `RSK_BOMBCHU_BAG` option (Single/Progressive), key `bombchuBags`.
MM gets the loaded slot's effective mask via a new `MM_SetComboSharedItems(mask)` export (mirrors
`SOH_SetComboSharedItems`, bound/pushed alongside it in `combo/ComboShip.cpp`) and a helper,
`Combo_MM_BombchuBagShared()`, so the vendored pokes below never include the family header. While the
family is effective: `mm/2s2h/Rando/GiveItem.cpp` `RI_BOMB_BAG_*` grants bombs only (chus untouched
unless already owned); `mm/2s2h/Rando/ConvertItem.cpp` `IsItemObtainable` blocks chu-ammo pickups
(`RI_BOMBCHU*`) until a bag is owned, substituting instead. `GiveItemForOracle` (`BenPort.cpp`) is left
unchanged — it runs at gen time against the loaded slot's mask, not the seed being generated, and MM
logic never gates on chus alone. Standalone MM (mask off/missing) keeps 2ship's default bag-grants-chus
behavior — the export is fail-open, never fail-into-suppression.

**Side fix (separate commit, not folded into Shared Items):** `SOH_GrantCrossItem`
(`soh/soh/OTRGlobals.cpp`) resolved a dormant "Progressive Magic Meter" through `Item::GetGIEntry()`'s
progressive resolver, which switches on `logic->GetSaveContext()->magicLevel` — stale/frozen once
`Combo_SOH_Rando_Reset` has ever rebound `Logic::mSaveContext` to a scratch save (true after any
generation). A second cross-granted magic upgrade re-resolved to single magic and was lost. Fixed the
same way as the Shared Items reader: resolve by `isMagicAcquired`/`isDoubleMagicAcquired` to a concrete
`RG_MAGIC_SINGLE`/`RG_MAGIC_DOUBLE` before the generic `itemNameToEnum` lookup.

## `SOH_RestoreRandoSettings`: upstream CVar renames + authoritative restore (2026-09-28)

Upstream appended these renames to the ConfigVersion7 updater, which existing configs already ran, so
older combo spoilers still carry the old keys. The restore renames them (values unchanged; the new key
wins if both are present):

| Old key (`gRandoSettings.`) | New key |
|---|---|
| `LogicRules` | `NoLogic` |
| `AllLocationsReachable` | `AllChecksReachable` |
| `SkipScarecrowsSong` | `StartingScarecrowsSong` |
| `Lacs{Stone,Medallion,Reward,Dungeon,Token}Count`, `LacsRewardOptions` | `Gbk…` (same suffix) |
| `CompleteMaskQuest` = 1 (Completed) | `ShuffleMasks` 1 + the six `Starting…Mask`, `StartingBunnyHood`, `StartingMaskOfTruth` 1 |
| `CompleteMaskQuest` = 2 (Shuffle) | `ShuffleMasks` 1 |

Before applying, every `GetAllOptions()` CVar is cleared (and `ExcludedLocations` emptied), so a key an
older spoiler lacks reads as the default, not the local machine's value. A user's `ship2ship.json`
keeps its stale leaf keys (no clash); those settings fall back to defaults.

## Majora's Mask entrance randomizer, B-M1 (2026-11-11)

**Why:** WomboComboShip's docs/plans/full-coop-sync.md §B1, and groundwork for cross-game entrances (§B2). MM had no
entrance shuffle at all. The owner asked for "every entrance random … the most random but still beatable".

**Design:** one combo-owned shuffler in the launcher (`combo/rando/CrossEntrance.h`) instead of a per-game
one, so §B2 can mix OOT and MM doors in the same pools. MM contributes its logic graph; the shuffler
classifies every two-way exit (overworld / interior / dungeon / grotto / boss / fixed, by MM scene id),
shuffles the enabled pools from the attempt's masterSeed (coupled or decoupled, per-type or mixed), checks
that everything reachable with every item in the vanilla layout stays reachable (no islands, no one-way
traps), and pushes `{target: newTarget}` into MM. The combined fill then proves the seed beatable with real
logic; a failed attempt reshuffles (`kEntranceFillAttempts` = 12, used only when entrance randomization is on).
The layout is **stored** in the seed (`entrances.mm`, plus `entranceSettings.mm` and a readable
`entranceSpoiler.mm`) and applied from there on reload, slot load and playthrough. It is never re-derived.

**`mm/2s2h/Rando/Entrances/ComboEntrances.cpp` (new, combo-owned):** `MM_DumpEntranceGraph` (regions, scenes,
connections, exits with condition strings), `MM_SetEntranceOverrides`, the override table, and
`Combo_MM_RedirectExit` (no-op unless `IS_RANDO` with a non-empty table). `MM_LoadComboRando`
(`BenPort.cpp`) loads the table from the slot's seed (an absent block clears it).

**Vendored seams (all `COMBO_BUILD`, no lines deleted):**
- `mm/2s2h/Rando/Logic/Logic.cpp` (`FindReachableRegions`): an exit's region is looked up through
  `Rando::Entrances::LogicTarget(exitId)`, so MM's own generator, the combo oracle and the playthrough all
  see the shuffled world. Declarations in `Logic.h`.
- `mm/src/overlays/actors/ovl_player_actor/z_player.c` (`func_808354A4`, loading zones and scene doors),
  `ovl_Door_Ana/z_door_ana.c` (visible scene-exit grottos), `ovl_En_Holl/z_en_holl.c` (scene-changer load
  planes): `play->nextEntrance = Combo_MM_RedirectExit(play->nextEntrance)` right after the exit-list read.
  Only walked-through exits are redirected. Void-outs, respawns, warps, Song of Time and cutscene transitions
  never pass these sites. MM's scene-variant swap (poisoned/cleared swamp, winter/spring) happens later, at
  `Play_Init`, from the canonical entrance, so it keeps working on redirected doors.
- `soh/soh/OTRGlobals.cpp`: `SOH_ReadComboEntranceCVars` reads the combo menu's `gCombo.Rando.Entrances.MM.*`
  CVars as JSON (the launcher and headless `comborando` read settings through soh exports, like the goal).

**Settings** (combo menu, Randomizer panel): Overworld, Interiors, Dungeons, Mix pools, Decoupled. They're
combo-owned CVars rather than new `RO_*` options: adding to MM's option enum would resize
`RANDO_SAVE_OPTIONS` in the MM save and break existing saves and team-state JSON. The seed carries what was
used.

**Not shuffled yet:** grottos (most MM grottos enter through one generic `GROTTOS` entrance plus respawn data
and need their own redirect), boss rooms, owl warps and the spawn, the Moon, Clock Tower, the Pirates'
Fortress complex, race tracks, Inverted Stone Tower, Zora Hall's inner rooms, and the Woodfall Temple
princess exit plus Ikana Castle's internal links (see `MmEnt::kFixed*`).

**Verified:** `comborando --mm-entrances all --count 20` 20/20 and `--mm-entrances
overworld,interior,dungeon,decoupled,mixed --count 20` 20/20 completable. A stored seed replays BEATABLE
through `--playthrough`; the same seed with every rewritten exit pointed at the Fisherman's Hut replays
NOT beatable (272 MM checks unreachable), which proves the validator applies the stored layout.

On future merges: re-apply the four one-line seams if upstream moves exit handling. Everything else is
combo-owned.

## Unified Inventory, U-M1 (2026-11-12)

**Why:** owner ruling (2026-11-11, recorded in the full-coop-sync plan's Findings log): both Links must have
every item, in both games, for every quest, trade and event. This replaces §B3's "child body keeps MM's
inventory, adult keeps OOT's" design.

**Seed setting** `unifiedInventory` (combo menu, Randomizer panel, "Both Links use every item";
`gCombo.Rando.UnifiedInventory`). It travels in the seed (part of `seedId`) and is pushed to soh with
`SOH_SetComboUnifiedInventory` before generation dumps, on reload, on slot load and after a generation
(`RestoreLoadedSlotGoal`). When on:
- **Every Shared Items family is shared:** `SOH_ReadComboSharedCVars` reports `SharedMaskAll()`, so every
  existing cross-game family (bows, bombs, bombchus, magic, wallets, hookshot, magic arrows, lens, Epona's
  Song, Song of Storms, masks, Soaring, warp songs) counts in both games through the existing reconcile.
- **OOT items work at either age:** `soh/soh/Enhancements/randomizer/ComboUnifiedInventory.cpp` (new,
  combo-owned) registers the three age-requirement VB hooks Timeless Equipment uses
  (`VB_PLAYER_/ITEM_/SLOT_MEETS_AGE_REQ`), gated by the seed flag at call time instead of a local cheat CVar,
  so both players in a room and the logic agree.
- **Logic knows:** `logic.cpp` `Logic::CanUse` (vendored, `COMBO_BUILD`) returns usable for the timeless set
  (bow, hammer, iron/hover boots, hookshot/longshot, tunics, Mirror Shield, Master/Biggoron sword, Giant's
  Knife, slingshot, boomerang, Kokiri Sword, Deku Shield) whatever the age. Kept age-locked on purpose: the
  Silver/Golden Gauntlets (child lift strength is age-based in the engine) and the adult trade sequence (its
  NPCs exist only in the adult era).
- **Masks as adult:** `settings.cpp` `FinalizeSettings` (the existing `COMBO_BUILD` force block) forces
  `RSK_MASKS_AS_ADULT` on, which already has SoH logic support.

**Verified:** `comborando --unified --count 10` 10/10 and `--unified --mm-entrances
overworld,interior,dungeon,mixed --count 10` 10/10 completable. Control: six `--unified` seeds replay BEATABLE
(e.g. sphere 16); the same six with `unifiedInventory` stripped replay NOT beatable (64 OOT checks
unreachable), which proves the fill really used the age-free logic.

**Still to come (owner's "all items"):** the Shared Items families the code marks deferred (Ocarina, Song of
Time, shields, bottles, health), more cross-game equivalents (swords, sticks/nuts, beans), and the
OOT-only ↔ MM-only item ports (§B4 Tier B/C) for items with no counterpart in the other game.

## Shared Bottles: pooled Shared Items family + Bottle Shelf (2026-11-12)

**Why:** owner ruling: 10 bottles, all 4 from OOT and all 6 from MM, every one usable at any time in both games.
Part of Unified Inventory, which turns it on along with every other family. It's also a toggle of its own
("Shared Bottles").

**Pooled families (`combo/rando/SharedItems.h`):** a new `SharedFamilyDef::pooled` flag. Unlike the progressive
families (OOT keeps its copies, MM's are trimmed, both sides converge on the higher tier), a pooled family keeps
EVERY copy in both pools, and the shared amount is the SUM of what each game found. `SF_BOTTLES` (key `bottles`,
cap 10) is the first. `PooledNames` lists each game's bottle items (they come pre-filled).
`ApplyPooledMirror` credits every copy owned on one side to the other side's logic as its generic name. It's
idempotent, and mirrored copies never count as "found" on the side that received them. The fill
(`CrossWorldRando.h`, no trim for pooled), the playthrough and the pare-down (`ComboPlaythrough.h`) all call it.
(WomboComboShip unit-tested it in `coop_tests`; those tests are not carried here.)

**Mirror before the searches (fixed 2026-11-26):** the playthrough and the pare-down ran the mirror after each
round's OOT search. A copy found on the MM side (an MM bottle, even one in an OOT temple) then reached OOT logic only
in the next round, and when that round opened nothing else the walk stopped one bottle short: seed `shared`/1009 from
the Archipelago fill rate stuck at sphere 8 with OOT's only bottle mirrored but never searched. Both now mirror before
the OOT search (`ApplyMirrorsBeforeSearch`), and the full-inventory pass, which never ran the pooled mirror, does too.
The session's reach fixpoint (`CrossWorldSession.h`, used by the fill and the Archipelago oracle) had the same order
and now calls the same helper. There the lag could only make the answer smaller, never larger, so it never let an
unbeatable seed through. `combo/tests/ComboPlaythroughTest.cpp` covers all four.

**Runtime:** each game keeps its native slots (OOT 4, MM 6) as the working set; bottles past them wait on a
**Bottle Shelf**: `soh/soh/Enhancements/randomizer/ComboBottleShelf.cpp` and
`mm/2s2h/Rando/MiscBehavior/ComboBottleShelf.cpp` (new, combo-owned). Neither save format changes: the shelf and
each game's `mirroredIn` count ride in the combo container (`combo.bottleShelf.{oot,mm}`), written in
`Combo_WriteGameSave` and pushed back in `Combo_ReadGameSave`, at the same moments as that game's own save.
`held = native slots in use + shelf`, `found = held - mirroredIn`. `SOH_/MM_GetSharedTier(SF_BOTTLES)`
reports `found`. The launcher's reconcile raises both sides to hold `oot found + mm found`, and a raise adds
mirrored empty bottles (a free native slot first, else the shelf). A shelf swap updates any C/D-pad button
(MM: every form) pointing at that slot. UI: `combo/gui/ComboBottleShelfWindow.cpp` (combo menu → "Open Bottle
Shelf"; `gCombo.BottleShelf.Open`).

**Save reads (fixed 2026-11-24):** the push in `Combo_ReadGameSave` is right for a load, but MM also reads its section
before each write: `SaveManager_SaveCurrentForCombo`'s read-modify-write, the flash owl and new-cycle writers, and the
Saria hint save. Those reads replaced MM's live shelf with the stored one and the write stored it back, so MM's
`mirroredIn` never moved from its stored value and MM counted its mirrored bottles as found in MM. Each reconcile then
added OOT's found count to both games again, until MM's six slots were full (one bottle found in OOT: up to 6 in MM
and 7 in OOT). MM's shelf bottles were also lost at every MM write. Those reads now keep the live shelf
(`LiveBottleShelfGuard`, `mm/2s2h/SaveManager/SaveManager.cpp`). A new save also starts with an empty shelf in both
games (`Combo_OnOOTSaveInit`); it used to inherit the shelf of the save each game had read last.

**One MM save per pickup (fixed 2026-11-24, the "laggy pickups" report):** the reconcile runs after every item
received in OOT (rupees and hearts too) and every randomizer give in MM, and `MM_RaiseSharedTier(SF_BOTTLES)` wrote
MM's save each time, even when no bottle was added. That write runs on the game thread: a read-modify-write of MM's
section plus a rewrite of the whole `.combosav`. The same write after a cross-game grant took 73-164 ms (median 92,
37 grants) on the owner's Steam Deck, measured from the `MM_GrantCrossItem` log lines. It now writes only when a
bottle was added. `MM_RaiseSharedTier` for the other families wrote after every give, before checking that the tier
moved, so a raise of N tiers wrote N times; it now writes once at the end, and only when the tier moved.
`gCombo.Debug.BottleSaveEveryReconcile` (off by default) brings back the old write, so one build
can time both with `gCombo.Debug.SaveTiming` (see boot-shutdown.md, "Save timing").

**One write per pickup (2026-11-25, "still some lag when collecting checks while playing mm"):** some pickups still
asked for several MM saves in a row. An OOT heart item found in Termina with shared health on is counted in MM
(`DeliverCrossItem` → `MM_GrantCrossItem`, which saves), and `SendForeignCheck` then saved again for the check
itself. A reconcile pass saved each game once per family it raised. Both are now batches
(`SaveManager_ComboSaveBatchBegin`/`End` and the `ComboSaveBatch` guard in MM; `Combo_PersistOOT` in
`soh/soh/OTRGlobals.cpp`). Inside a batch a save request only marks a save as owed, and the end of the outermost batch
writes it once, with the state as it is then. `SendForeignCheck` is one batch. The launcher brackets each
`Combo_SharedReconcileNow` pass with `MM_`/`SOH_ComboSaveBatchBegin`/`End` (optional symbols), and MM's batch ends
first. MM writes on the calling thread, and OOT's save runs on OOT's save thread and holds the container meanwhile.
Each batch ends within the same call, so no write moves to a later frame or another thread. The reconcile itself still
runs at the end of the frame, never from inside a give.

What the owner's v0.1.2 Deck log shows (2026-11-25; measured from log timestamps):
- Back-to-back pickups in Termina are 2 game frames apart (100 ms) when nothing stalls.
- After an MM item, the next pickup landed on the 50 ms frame grid 64 times out of 69.
- After an OOT item found in Termina, it was off the grid 58 times out of 63. The stall was 74-171 ms (median 111,
  n=14 back-to-back pairs). The only code between that log line ("MM delivered foreign item") and the end of the
  pickup is `SaveManager_SaveCurrentForCombo`.
- In v0.1.0, MM items stalled too (110 of 119 off the grid), from the bottle-reconcile save fixed above.

**Smaller read for the live MM save (2026-11-25):** `SaveManager_SaveCurrentForCombo` read the whole stored section
(the launcher dumped it, MM parsed it), and then overwrote the two big parts of it:
- `newCycleSave.save` with the live save
- `owlSave` with the live state, or dropped it

The owner's slot loads from an owl save, so the section holds two whole saves.

The live save now reads through `Combo_ReadGameSaveForLiveWrite` (pushed by the optional `MM_SetComboLiveWriteRead`).
The launcher leaves both parts out and keeps only the three owl-blob fields the write carries over
(`isOwlSave`, `shipSaveInfo.pauseSaveEntrance`, `shipSaveInfo.respawn`), and only when `gComboOwlBlobSlot` says
gSaveContext descends from the blob. The write builds the same document from that as from the whole section:
- A blob shaped differently is handed over whole, so it fails the same way.
- A section of another version is read whole, for its migrations.
- The bottle-shelf and shared-health side effects of the read are unchanged.

`gCombo.Debug.MmSaveFullRead` (off by default) brings back the whole read, so one build can time both with
`gCombo.Debug.SaveTiming`.

**Saves that freeze the game for seconds on the Steam Deck (2026-11-25, "it froze for a considerable amount of time
at 1:44 am"):** the owner's v0.1.2 SaveTiming capture (one 50-minute MM session, saves on the microSD card) has
86 MM live saves and 51 OOT container writes. Measured:
- 81 MM saves took 48-130 ms in the write phase (median 88). Five took 0.6-3.1 s, in two runs: 01:10:20-27 (1.2 and
  2.6 s, with one OOT write of 0.9 s between them) and 01:43:42-01:44:06 (0.6, 1.1 and 3.1 s).
- Read and serialize were normal in those five saves (22-27 and 18-31 ms). Only the write phase was slow, and it is
  the only part of the save that touches the disk.
- Two of the five had no OOT write within 30 s, so they were not waiting behind OOT's save.
- The slow saves did not come after more writes than usual.

So the container's file write and rename stalled. That fits the card being slow for a while (inferred). Nothing here
changes the format or when saves happen. `FlushContainer` has no fsync; it writes a temp file and renames it over the
container. The capture could not tell which system call blocked. The timing now also covers the temp file's open, and
after a write of `kSlowWriteMs` (250 ms) or more the launcher samples the kernel's dirty and under-writeback page cache
(Linux, `/proc/meminfo`). Each game logs such a write as a warning even with `gCombo.Debug.SaveTiming` off. MM's
frame line also reports frames over 2 s when saves took most of the frame.

**The fix (v0.1.3, owner-approved 2026-11-25):** container files are now written on a save writer thread of their
own, so a stalled card holds back only the file, never the game. The game that saves still updates the launcher's
in-memory container and serializes it, so its cost per pickup is the read, serialize, parse and dump measured above,
and the disk part is gone from it. A crash now loses whatever has not reached the disk yet; how that is bounded, and
how erases, copies and quit are ordered behind the writes, is in boot-shutdown.md, "Save writer thread".
`gCombo.Debug.SyncSaveWrites=1` brings back the old write on the thread that saved, so one build can A/B both.

**Vendored seams (`COMBO_BUILD`, only while the seed shares bottles):**
- `soh/.../randomizer.cpp`: bottle obtainability stays `CAN_OBTAIN` with full slots (otherwise the randomizer
  substitutes the bottle with junk), and `Randomizer_Item_Give` shelves a bottle that arrives with no free slot.
- `mm/2s2h/Rando/ConvertItem.cpp` (`IsItemObtainable`) and `mm/2s2h/Rando/GiveItem.cpp` (`Rando::GiveItem`): the same
  two seams for MM.
- `soh/soh/OTRGlobals.cpp` / `mm/2s2h/BenPort.cpp`: the `SF_BOTTLES` case in Get/RaiseSharedTier.

**Verified:** `comborando --unified --count 10` 10/10. `--shared-items bottles` places exactly 10 bottle items
(4 OOT + 6 MM), generates and replays BEATABLE. In-game shelf/swap: playtest.

**Known limits:** bottle CONTENTS stay per game (a fairy caught in OOT stays in OOT's bottle). Sharing contents
would need a translation table for one-game contents (Big Poe, Deku Princess, Gold Dust...). An MM bottle stolen
by Takkuri lowers MM's found count, but nothing is ever taken back from OOT.

**Pause-menu box (2026-11-12, owner: "add a box … so everything is accessible"):** the Bottle Shelf lives in each
game's own pause item screen through the item cycling both ports already have. Put the cursor on a bottle slot
and press A, then left/right rotates that slot through the shelf; the neighbouring bottles show beside the slot
and the C-button updates on the spot.
- OOT: `soh/src/overlays/misc/ovl_kaleido_scope/z_kaleido_item.c` (vendored, `COMBO_BUILD`):
  `KaleidoScope_HandleItemCycles` / `KaleidoScope_DrawItemCycles` call `Combo_HandleBottleCycles` /
  `Combo_DrawBottleCycles` (`ComboBottleShelf.cpp`). These drive the stock
  `KaleidoScope_HandleItemCycleExtras` per bottle slot with previous = shelf back and next = shelf front, then
  rotate the shelf.
- MM: `mm/2s2h/Rando/MiscBehavior/KaleidoItemPage.cpp` (vendored 2S2H, `COMBO_BUILD` helpers outside the hook
  macros, no-op stubs otherwise): bottle slots join the trade slots as cycle-able, and a step rotates the shelf
  (`Combo_MM_BottleCycleStep`).
The ImGui Bottle Shelf window stays as a secondary tool, for filling an empty slot from the shelf.

**More equivalents (2026-11-12):** `SF_OCARINA` (OOT Progressive Ocarina ↔ MM Ocarina of Time, MM tier 1)
and `SF_SONG_OF_TIME`, with Get/Raise cases in both DLLs. Both only become effective when MM's pool actually
holds the item. On default settings MM starts with its ocarina and Song of Time, so the generator logs "MM pool
has none … not shared" and leaves them alone. Swords (Kokiri ↔ MM Progressive Sword would trim MM's Razor and
Gilded tiers too), shields and hearts need their own family shapes and are not done yet.

## Cross-game entrances, B-M2 (2026-11-12)

**Why:** WomboComboShip's docs/plans/full-coop-sync.md §B2. The owner's ruling: "a full slurry … you never know which game
you'll end up in", and Link **keeps his age** across games (enter Termina as adult, you're adult there).

**Design:** the B-M1 launcher shuffler gains a cross pass (`ShuffleCrossEntrancesForAttempt`, `CrossEntrance.h`).
After each game's own shuffle it reads both games' *current* two-way connections (OOT: `SOH_DumpEntranceGraph`;
MM: the B-M1 graph with its overrides) and pairs a percentage of same-kind connections (overworld / interior /
dungeon) across games. For an OOT door `A→B` and an MM door `a→b`, entering OOT's door leads to `b`, leaving `b`
leads back to `A`, and the mirror holds for MM. The layout is stored in the seed (`entrances.cross` = `{oot:
{dest: mmEntrance}, mm: {dest: ootEntrance}}`, with `entranceSettings.cross` and `entranceSpoiler.cross`) and
applied from the seed on playthrough. It is never re-derived.

**Logic (age-tagged, both ways):** each game's oracle treats a crossed door as an exit out of its own graph and
reports which ages reach it (`"D:c"` / `"D:a"`). The combined fixpoint (`ApplyCrossEntrances`) turns that into
an arrival pseudo-item for the other game (`@combo:arrive:<game>:<dest>:<c|a>`), which roots the arrival region
at that age:
- OOT: one capture-free condition per arrival slot (`ArrivalCondition<I>`, SoH's `ConditionFn` is a raw pointer)
  on an exit appended to `RR_ROOT_EXITS`. Crossed doors are disconnected and found again by identity (parent +
  original target), because SoH rebuilds its region table.
- MM: arrivals are extra search roots per age. Termina reached only through crossed doors before the portal
  opens has no save-warp root (`@combo:mmNoRoot`).
The fill's fixpoint, the playthrough and the pare-down all run the same loop.

**Runtime:** `Entrance_OverrideNextIndex` / `Entrance_OverrideDynamicExit` (OOT) and `Combo_MM_RedirectExit`
(MM) look the destination up in the seed's table and call `Combo_RequestCrossSwitch`. MM → OOT passes the raw
OOT entrance (`|0x10000`) so `title_setup` skips OOT's own override. Age is kept because OOT reopens its save.

**Bug found while verifying (fixed):** with OOT's own entrance shuffle off, `SOH_ShuffleEntrancesForCombo`
returned before burning the oracle's lazy init. That init (`RegionTable_Init`) then ran on the fill's first
query, silently reconnecting every crossed OOT door. Generation "passed" against a world the save doesn't play,
and the replay correctly failed it. `SOH_SetCrossEntrances` and `SOH_DumpEntranceGraph` now burn the init
first, `EnsureEntranceData` stops trusting a door-index map that points at destroyed doors, and
`ComboCross_CollectReached` logs a tripwire (`[ComboCross] TRIPWIRE`) if a crossed door is ever connected again.

**More found by the seed batches (fixed):**
- A replayed OOT ER layout (`EntranceShuffler::ApplyEntranceOverrides`) connected each shuffled door but never set
  its replacement, so a door reported its *original* destination and 16 crossings collided on replay. Fenced
  seam in `soh/soh/Enhancements/randomizer/entrance.cpp`: `entrance->SetReplacement(overrideEntrance)`, the same
  value `ShuffleAllEntrances` records.
- A shuffled layout can list one two-way connection from both sides; the pairing now dedupes by door so a crossing
  is never overwritten by another.
- Every static-data dump re-runs `RegionTable_Init`, so SoH's door-index map can hold freed pointers, and a
  rebuilt door can reuse the old address. The liveness test checks the door is live *and* still carries its
  index. The stale map made one attempt in ten pair nothing (and only without verbose logging). An attempt that
  pairs nothing now fails loudly instead of shipping a cross-game seed that crosses nothing.

**Settings** (combo menu, Randomizer panel, "Cross-Game Entrances"): Overworld, Interiors, Dungeons and a
"Doors crossed" percentage (`gCombo.Rando.Entrances.Cross.*`). **Full Slurry** turns on every entrance shuffle
in both games (OOT overworld/interiors(all)/dungeons/grottos + mixed pools, MM overworld/interiors/dungeons) and
crosses 100%. Headless: `comborando --cross overworld,interior,dungeon|all[,pct=N]`.

**Not crossed yet:** grottos and boss rooms (MM has no grotto pool yet), owl/warp destinations, spawns.
Adult Link's *body* in MM is the next milestone: logic and the runtime switch already keep the age.

## Adult Link in Termina, B-M3a (2026-11-12)

**Why:** owner ruling 2026-11-12, age is kept across games: enter Termina as adult and Link IS adult there.

**Design:** adult Link in MM is MM's human form for play (items, masks, controls, MM's own animations) with
OOT's adult body. The two engines share Link's rig: the same 22-limb player skeleton layout and the same animation
format. MM's Fierce Deity is OOT's adult Link at 1.5x scale, so MM's adult animation set, adult voice bank and
adult joint offsets already exist.
- **Body** (`mm/2s2h/Rando/MiscBehavior/ComboAdultBody.cpp`, combo-owned): OOT's `gLinkAdultSkel` is loaded
  from OOT's resident ResourceManager (CrossRMRegistry, scoped load). `Player_DrawImpl` draws it with MM's joint
  table, and every limb model is submitted as an `__OTR__@oot:` routed display list. MM's hand / sheath / waist
  picks for human Link map to OOT's adult models (sword in hand → Master Sword, Great Fairy's Sword → Biggoron's,
  Hero's/Mirror shield → Hylian/Mirror, bow, hookshot, ocarina, bottle). The sheath limb carries sword + sheath +
  back shield as one OOT model, so MM's separate back-shield draw is skipped. First person uses OOT's adult arms.
  OOT's adult eyes/mouth go on segments 8/9, and OOT's tunic color goes in env color.
- **Dimensions** (`z_player.c`, fenced): adult age properties = Fierce Deity's entry (animations, voice, joints)
  with OOT's own adult lengths (ceiling 56, ledges, water depths, wall radius 18, root-motion scale 1.0).
- **Age source:** OOT's live save. OOT captures age + tunic at the switch door (`SOH_GetComboLinkState`), the
  launcher pushes them into MM before every MM boot/resume (`MM_SetComboLinkState`) and mirrors them into the
  container (`combo.link`) for a slot that resumes straight in MM.

**Verified (headless, Xvfb):** an OOT save loaded as adult, crossed to South Clock Town: the launcher logs "Link
enters Termina as ADULT" and the frame shows adult Link (Hylian Shield and Master Sword on his back), walking and
swinging the sword.

**Not done yet:** masks are drawn at child scale on the adult head; held MM items (bombs, sticks) keep MM's hand
offsets; Goron/Zora tunic effects are cosmetic only. Debug hook: `COMBO_DEBUG_CROSS=<mm entrance>[,adult]`.

## Pots & grass in both games' pools (2026-11-12)

Owner ask: pots and bushes in the pool for MM too. MM (2ship) already had scenery-drop shuffles
(`RO_SHUFFLE_POT_DROPS`, `RO_SHUFFLE_GRASS_DROPS`, plus crates/barrels/snowballs/trees/hives) in its own rando menu,
and the combined fill takes whatever checks each game's dump lists. Verified that it holds up: MM pots + grass grow
MM's pool from 284 to ~1,820 checks. One seed put 130 OOT items (36 progression, e.g. Biggoron's Sword) in MM pots
and grass. With pots + grass in BOTH games plus full-slurry entrances (OOT ER + MM ER + 100% crossing), 5/5 seeds
generate and replay BEATABLE, and 874 of 1,094 cross-game items sit in pots or grass. MM's draw code already renders
foreign items at its grass/pot drop sites.

Combo menu, Randomizer panel, "Pots & Grass": one checkbox each for pots and grass/bushes that sets BOTH games
(OOT "All", MM on). Each game's own menu keeps the finer options.

## Termina polish: tunic color, adult speed, quick pickups, "?" scenery, shuffle everything (2026-11-12)

- **Tunic color:** adult Link in MM wears the player's color choice: OOT's cosmetics editor for the tunic OOT
  has equipped (`gCosmetics.Link.{Kokiri,Goron,Zora}Tunic`), else MM's "Human Tunic" cosmetic
  (`gCosmetic.Player.HumanTunic`) for green. Read every frame, so editing it live shows at once. Verified
  headless: a magenta OOT Kokiri tunic logs `tunic 0 color 200,30,200` in MM.
- **Adult speed:** OOT's adult Link is faster than child: `sBootData[PLAYER_BOOTS_KOKIRI]` runs 6.0 against
  child's 5.5, with adult acceleration and turning. MM's human Link uses exactly OOT's child row, so adult in MM
  now gets OOT's adult row in MM's boot-register layout (`z_player_lib.c` `func_80123140`, fenced).
- **Quick pickups (OOT randomizer style):** items from pots, grass, crates, barrels, snowballs, trees, hives,
  butterflies, enemy drops, wonder items and freestanding pickups are given on touch, with a sound and a
  notification. No get-item cutscene and no text box, whatever the item
  (`Rando::MiscBehavior::IsQuickPickupCheck`, CheckQueue.cpp).
- **"?" on shuffled scenery:** with "Container matches contents" off, an unchecked shuffled pot, crate (both
  sizes) or barrel in MM shows 2ship's own "?" model (`gPotRandomDL`, `g{Small,Large}RandoCrateDL`,
  `gBarrelRandoDL`). Bushes and cuttable grass already did. Before this, pots drew the MAJOR texture and
  crates/barrels the JUNK one. Snowballs, trees and hives have no "?" model yet.
- **Shuffle EVERYTHING (both games):** one button in the combo menu's Pots & Grass section turns on every
  scenery/drop shuffle both games have: OOT pots/grass/crates/rocks/boulders/trees/bushes/icicles/red ice/signs/
  freestanding/wonder items/beehives/cows/fairies; MM pots/crates/barrels/snowballs/grass/trees/hives/
  butterflies/freestanding/wonder items/cows. That's ~4,700 checks. With full-slurry entrances on top, 3/3 seeds
  generate and replay BEATABLE (about 138 crossed doors each).

## D-pad slots + shared button layout (2026-11-12)

- **D-pad item slots in both games:** one combo setting (`gCombo.DpadEquips`, on by default, a checkbox under
  Unified Inventory) drives each game's own D-pad equips (SoH `gEnhancements.DpadEquips`, 2ship
  `gEnhancements.Dpad.DpadEquips`), so MM gets four more item buttons and the two games never disagree.
- **Shared equips:** what sits on C-left/down/right and the D-pad travels with Link across every switch.
  Each game describes its layout in game-neutral keys (`bow`, `hookshot`, `bombs`, `bottle:milk`,
  `mask_bunny`...; any ocarina = `ocarina`, hookshot/longshot = `hookshot`) in combo-owned `ComboEquipShare.cpp`
  on both sides. The launcher carries it across. The receiving game puts a key on the same button only if it
  owns that item, and otherwise keeps what that button had. OOT captures its layout at the switch door (its
  save context is gone when the launcher asks). Verified headless: OOT bombs on C-left show on MM's C-left after
  crossing; an OOT-only item (Ruto's Letter) on D-up is left out.
- **Only a crossing carries it (2026-11-25, playtest #19):** a save loaded from file select keeps the buttons it
  was saved with. Before, `Combo_HandOffToMM` pushed OOT's layout on every MM entry, file loads included: loading
  a slot last saved in MM read OOT's just-loaded save (`SOH_GetComboButtons` falls back to the live save when no
  door capture is pending) and MM applied it on its first frame, so MM's C buttons and D-pad always came back as
  OOT's. Now the launcher marks a file-select resume (`g_PendingMMEntryIsSaveLoad`) and sends MM no layout then.
  A reset or owl-save quit ends on OOT's file select, so `Combo_HandOffToOot` sends OOT no layout either; before,
  MM's layout waited there and landed on the next slot to start in OOT.
- **The form and the worn mask follow the same rule (2026-11-25):** MM saves both (`playerForm`, `equippedMask`), so a
  file-select resume sends MM neither and MM keeps what it saved. Before, OOT's form (`Combo_OotForm`, which is per
  process and in no save) and OOT's live mask (none, since OOT parks before its first Play frame) were pushed: an MM
  save made as a Goron or with a mask on came back human or unmasked. MM also drops an OOT mask worn in Termina on
  every `OnSaveLoad`, since no save records it; a crossing puts the door's mask back on its first frame. After a
  reset or owl-save quit, OOT gets the human form and no mask instead of MM's. Age and tunic still come from OOT on
  every entry. OOT's own save now keeps the form too (see "Form travels with Link" below), so a reset or owl-save
  quit no longer leaves MM's form on the next OOT slot.
- **OOT's age rule holds on Hyrule's buttons (2026-11-25, playtest #21):** the owner equipped MM's bow in Termina and
  child Link could use it back in Hyrule. The layout's `bow` key resolved to OOT's own `ITEM_BOW`, and OOT checks an
  item's age only in its pause menu, not on use, so nothing stopped him. Vanilla OOT never puts such an item on a
  button: its pause menu refuses it, and its age swap trades whole button sets.
  - **Rule:** `Combo_PauseItemAgeOk` (ComboPause.cpp) is OOT's `CHECK_AGE_REQ_ITEM` for what a button holds. An MM item
    is judged as the OOT item that runs it (`Combo_PauseForeignHostItem`: bow, hookshot as Longshot, sticks, beans...).
    MM items with no Hyrule twin (MM's magic arrows, masks, the Pictograph Box) have no age rule.
  - **Where it runs** (`KeepAgeRule`, ComboEquipShare.cpp; randomizer saves only): on the C buttons and the D-pad
    after a crossing's layout is applied, on the first Play frame after every save load (a save made by an older
    build loses an item it can't use), and at OOT's age swap (`Inventory_SwapAgeEquipment`, z_parameter.c).
  - **A refused button** goes back to what that age had there: OOT's save before the crossing, or the new age's own
    set at an age swap, as vanilla's swap would. That needs Link to be able to use it, still hold it, and not have it
    on another button; otherwise the button is emptied. The log line is "OOT's age rule takes item XX off button N".
  - **Lifted** (`Combo_AgeRulesLifted`, read on every call; owner 2026-11-25: "all these rules ... should not apply
    with the 'both links use every item' or unrestricted items cheat"): the seed's "Both Links use every item"
    (Unified Inventory: menu CVar `gCombo.Rando.UnifiedInventory`, seed key `unifiedInventory`, live flag
    `gComboUnifiedInventory`), SoH's Timeless Equipment (`gCheats.TimelessEquipment`), and the Unrestricted Items
    cheat of either game (`gCheats.NoRestrictItems` for OOT, `gCheats.UnrestrictedItems` for 2S2H; linked in Both
    games). Masks as Adult lifts it for OOT's masks. The same switches lift the use-time refusal of MM items in
    Hyrule (`Combo_PauseForeignAgeOk`) and OOT's age rule for OOT items in Termina (`SOH_ComboTermina_ItemAgeOk`,
    which ignored Unified Inventory before).
  - **Not changed:** Termina still greys and refuses an OOT item Link's age can't use rather than taking it off the
    button (MM's own rule for restricted items).

## MM transformations in Hyrule, Goron body (B-M6a, 2026-11-12)

**Why:** owner ask, "items and transformations work anywhere between games" (full-coop-sync.md §B4 Tier C).

**Design:** the mirror of adult Link in Termina. MM's forms share Link's rig with OOT (22-limb player skeleton, same
animation format), and MM's Goron walks, runs, jumps and climbs with the SAME human `link_*` animations OOT plays.
So a form in Hyrule is OOT's player and movement with:
- **Body:** the form's MM skeleton, drawn from MM's resident ResourceManager. Limb models are `__OTR__@mm:`
  routed, hands map to the form's own (open / closed / bottle), with no sheath or shield and no gauntlets or
  boots. The Goron's eyes go on segment 8. Combo-owned file: `soh/soh/Enhancements/randomizer/ComboForms.{h,cpp}`.
- **Dimensions** (`z_player.c`, fenced): OOT adult's entry with MM's Goron ceiling 70, root-motion scale 0.74,
  water depth 50 and wall radius 19.5.
- **Rules until moves are ported:** B (sword) is off, and C only takes masks and the ocarina, as in Termina.
- **Animations from MM:** `ResourceMgr_LoadAnimByName` routes `__OTR__@mm:` animation paths to MM's
  ResourceManager. The header layout and frames (22 joints + face word) are identical, so OOT's player can play MM's
  form animations (`gPlayerAnim_pg_*`) for the moves that need them.
- **Trigger:** wearing the Goron Mask transforms (OOT's Goron Mask IS MM's through Shared Items); wearing any
  mask while transformed changes back. Setting `gCombo.Forms.InHyrule` (on by default).
- **Form travels with Link:** OOT puts the form in the link state it captures at the switch door (bits 3-5). The
  launcher pushes it into MM, which sets `playerForm` on its `OnSaveLoad` (before Link spawns), and brings MM's
  form back into OOT on the return (`SOH_SetComboForm`). The container keeps it too (`combo.link.form`). Only a
  crossing carries it; a save loaded from file select keeps MM's saved form (see "D-pad slots + shared button layout").
- **OOT's save keeps the form (2026-11-25, owner: "whatever form the save was made in was saved"):** an extra,
  optional SoH save section `comboForm` (version 1, `{"form": 0..4}`, `ComboForms.cpp`, registered by
  `Combo_FormSaveRegister`) is written with every OOT save, so the next load of that slot gets Link back in the form
  he was saved in. No existing section, save version or `COMBO_RELEASE_VERSION` changed. A save without the section
  loads human, and a build that doesn't know the section logs "unloadable section comboForm" and skips it (its own
  saves then drop it, so the slot loads human again).
  - **Load order:** `SaveManager::LoadFile` runs the init functions (the form goes human, so nothing of the previous
    slot stays), then the section (`LoadFormSection`, through `Combo_OotSetForm`, which falls back to human when the
    form's MM skeleton is unavailable), then the `OnLoadFile` hook. `OnLoadGame` follows and its "IS_RANDO" init
    (`ResetFormOfPreviousSlot`) sets human when `Combo_FormsAllowed` is off (forms switched off, or a vanilla slot).
    All of this runs before Play, so Link spawns in the form without a visible switch. A new save starts human too.
  - **Crossings win over the save:** `SOH_SetComboForm` now only stores the form (`Combo_OotSetCrossingForm`). The
    `OnLoadFile` hook applies it after the slot has loaded, so MM's form beats the one the slot was saved with.
    Later OOT saves keep it. A reset or owl-save quit sends -1 (nothing), so the next slot loads its own saved form.
  - **Not saved:** the worn mask (OOT never saved masks). The save thread reads the live form, so a form changed
    while a save is queued may be stored a few frames early.
- **Logic credits nothing for a form in Hyrule** until its moves are real (§B4 Tier C rule).

**Verified (headless, Xvfb):** Goron Link standing and walking in Link's house; becoming a Goron in Hyrule and
crossing to South Clock Town arrives as MM's native Goron (Punch/Curl on the HUD). Debug hook:
`COMBO_DEBUG_FORM=goron`.

**Goron moves in Hyrule (2026-11-12, B-M6b)** (z_player.c, fenced; built on OOT's own systems, after MM's code):
- **MM's own animations** where MM has them: idle `pg_wait`, chest open, climbing, punches, curl. They're routed with
  `COMBO_MM_ANIM` through a wrapped `GET_PLAYER_ANIM` and the Goron age properties.
- **Punch (B):** LEFT → RIGHT → BUTT, a B press mid-punch buffers the next, and there's a small lunge. The fist drives
  the two melee quads (`gComboGoronPunchLimb`, placed in `Player_PostLimbDrawGameplay`) with OOT's hammer-swing
  damage: it hurts enemies and breaks hammer rocks. Verified headless: during a punch the live quad sits at the
  fist, 30-50 units in front of Link and 25-50 high, with AT on.
- **Curl / roll / spikes / pound (hold A):** it starts where Link would roll, so talk, doors and climbing keep
  priority, and plays MM's `pg_maru_change`. The roll steers with the stick and speeds up to 12, bonks off walls,
  and its front hurts (hammer swing). Spikes come out at full speed with magic (up to 18, drain 1 magic every 10
  frames, hammer-jump hits). B while curled = the ground pound: jump, hang, slam, then OOT's hammer impact (quake,
  stun) plus a shockwave and a short all-round hit. Releasing A uncurls. In water a Goron can't roll.
- **The ball** is MM's `gLinkGoronCurledDL` (+ spike shell `object_link_goron_DL_00C540`), drawn instead of the
  skeleton, scaled 1.15 and spinning with speed. MM draws it with segment 0x0C on a run of end-markers
  (`Scene_SetRenderModeXlu(play, 0, 1)`), and the ball's display list calls into 0x0C at an offset. Leaving 0x0C
  on OOT's 2-command cull list ran into garbage ("Unhandled OP code 0x10/0x14"), so the ball draw sets MM's list.

**Not yet:** Goron shielding curl (R), drums, Goron sounds/voice, lava immunity and heavy switches in Hyrule,
logic abilities. Then Zora, Deku and Fierce Deity.

## All four MM forms in Hyrule (B-M6c, 2026-11-12)

The Goron design (above) now covers every form; `ComboForms.cpp` holds a per-form table (skeleton, object, model
prefix, hands, eyes/mouth).
- **Zora:** MM's Zora body, eyes and mouth. Idle, chest and climb use MM's `pz_*` animations. B = the 3-hit
  Zora attack (`pz_attackA/B/C`, sword-class damage). It breathes underwater like the Zora Tunic
  (`COMBO_WATER_PROOF`). MM's Zora entry: OOT adult lengths, water depth 50. Trigger: OOT's Zora Mask (Shared Items).
- **Deku:** MM's Deku body (one hand model; its head reads no eye segment). B = the Deku spin (`pn_attack`), a hit
  centred on the body. MM's Deku entry: child base, ceiling 35, root scale 0.3, shallow water depths.
- **Fierce Deity:** MM's FD body (MM's own `object_link_boy`, routed so it never collides with OOT's). Its eyes
  and mouth are single textures. It keeps B: OOT's sword system with FD's sword-in-hand model. OOT adult body.
- **Deku / Fierce Deity in Hyrule come from Termina:** OOT has no Deku or FD mask item, so these forms arrive
  with Link (the form carries both ways: combo ids 0 human, 1 Goron, 2 Zora, 3 Deku, 4 FD ↔ MM `playerForm`).
  Wearing any mask in Hyrule turns Link back.
- **Root motion:** OOT hardcodes child = 0.64 for the animation's root translation. A form uses its own body's
  factor (`ageProperties->unk_08`: Deku 0.3, Goron 0.74, Zora / FD 1.0) as MM does, so forms stand on the floor.
- **Goron is heat-proof** in Hyrule (`COMBO_HEAT_PROOF`, counts as the Goron Tunic at OOT's five heat checks).

Verified headless (Xvfb), each form standing in Link's house, plus the B move of each: Goron punch/roll/pound,
Zora fin attack, Deku spin, and FD drawn with the sword. No renderer errors, no missing MM animations.
`COMBO_DEBUG_FORM=goron|zora|deku|fd`. Round trip verified: Goron in Hyrule → South Clock Town as MM's Goron
→ back to Link's house still a Goron (`COMBO_DEBUG_MM_RETURN=<oot entrance>` is the MM-side debug hook).

**Not yet:** Zora fast swim / fin boomerang / barrier, Deku water hop / bubble / flowers, Goron shield curl /
drums, FD sword beams, wearing Deku/FD masks from OOT's own inventory, logic abilities.

## MM forms in Hyrule, made 1:1 (B-M7, 2026-11-12)

**Why:** owner tested B-M6d: "goron link just makes adult link sounds in OOT and can't throw his special punches".
Owner rule: every cross-game move/item must look, sound and feel 1:1 with its home game (port the real MM code and
assets); "counts as an OOT item" means only the damage/puzzle credit.

- **Form B attacks start from OOT's attack handler** (`Player_ActionHandler_8`), i.e. from every state a sword swing
  could start (lock-on strafing, after landing...), instead of a 10-action whitelist. Goron/Zora/Deku never fall
  through to a sword slash there.
- **Hit shapes are MM's:** Goron fists `D_801C09B8`/`D_801C0970`, butt `D_801C0A90`/`D_801C0A6C`, Zora jabs from the
  forearm fins `D_801C0A00`/`D_801C09DC`, Zora kick from the right shin. OOT's left-hand sword code no longer
  overwrites form quads (it moved the butt slam to the left hand and drew a sword trail).
- **Guest audio (MM's sound engine inside OOT):** `MM_ComboGuestAudio*` exports (mm `ComboGuestAudio.cpp`), OOT side
  `soh/.../ComboGuestAudio.cpp`. MM is booted at startup and only its audio thread stops while OOT runs, so OOT's
  game thread runs MM's `Audio_Update` (in OOT's `Audio_Update`) and OOT's audio thread renders MM's buffer and adds it
  to OOT's (`OTRAudio_Thread`). MM music players are stopped at begin; guest sounds play at positions owned by the
  bridge (Link, or slots for actors), never pointers into OOT memory; all stopped at the OOT->MM handoff
  (`SOH_PrepareForTransition`). OOT's Master/SFX sliders drive MM's levels.
  - Every OOT voice line while transformed plays in the form's MM voice bank (0x6800 + line + MM offset: FD x0,
    Goron x6, Zora x5, Deku x4), in `Player_PlaySfx`.
  - Goron punch swing, curl/uncurl, roll (per turn), spike charge, wall bounce, pound jump/impact: MM's sounds.
- **Zora fins = MM's EnBoom** (`ovl_En_Boom/z_en_boom_combo_fins.c`, params `COMBO_ZORA_FIN_LEFT/RIGHT`): tap B jabs,
  hold B readies (MM `pz_cutterwait*`), release throws both fins (`pz_cutterattack`, frame 6), MM's curve/homing/speed,
  per-fin catch (`pz_cuttercatch`). Forearm fins drawn as MM's own models (`object_link_zora_DL_00CC38/00CDA0`),
  tucked/full-size/hidden in flight (MM `func_80126BD0`). Hit = `DMG_BOOMERANG` (same bit as MM) -> every boomerang
  target in Hyrule; fetches items/tokens.
- **Deku bubble = MM's EnArrow bubble** (`ovl_En_Arrow/z_en_arrow_combo_bubble.c`, params `ARROW_COMBO_DEKU_BUBBLE`):
  hold B to blow (MM `pn_tamahakidf`/`pn_tamahaki`, head squash + lean, breath sound), release to fire; MM's flight,
  shrink, wobble, framebuffer-refraction draw (`FB_WriteFramebufferSliceToCPU` + `gameplay_keep_DL_06F380`), bounce off
  reflective hits, pop + MM's wall splat (EffectSsSbn ported into the popped actor). 2 magic per bubble, no seeds. Hit =
  `DMG_SLINGSHOT` (eye switches, enemies).
- **Goron lifts like the Golden Gauntlets** (`Player_GetStrength`).
- Menu: "Form moves count as items" (`gCombo.Forms.ItemAnalogs`, on) and "Anchor color on every tunic"
  (`gCombo.Cosmetics.AnchorTunicSync`, off): the Anchor color is written to OOT's 3 tunic slots and MM's human/Deku/
  Goron/Zora/FD tunic slots; each game re-applies both games' patches (`SOH_/MM_ComboApplyCosmetics`).

**Verified headless (Xvfb, docker, both ROM archives extracted by the AppImage):** Goron punch from idle and from a
walk (MM goron voice 0x68C0 + MM punch swing, guest mix peaks 15k-30k); Zora hold-B -> both fins thrown, both caught,
repeating; Deku hold-B -> bubble grows (breath sfx), fires, pops on walls / shrinks away, repeating; no renderer errors.
Bugs found and fixed by those runs: unresolved `Actor_PlaySfx` (MM name) kept libsoh from loading; OOT put the fins/
bubble away instantly (item not on a "button"); hold-B re-triggered the item mid-change; segmented billboard matrix
needs 2S2H's `| 1`. Harness hooks: `COMBO_DEBUG_BOOT_PLAY=<entrance>`, `COMBO_DEBUG_FORM_B`, `_WALK`, `_HOLDB`,
`COMBO_DEBUG_AUDIO`, `COMBO_AUTO_EXTRACT`.

**Not yet:** full MM animation sets for walking/running/jumping as each form; HUD B icon per form (MM shows punch/fins/
Deku nut); Goron shield curl (R) and drums; Zora barrier/fast swim; Deku hop/flowers; FD beams; logic credit.

## B-M7.1 (2026-11-12): return-to-Hyrule bounce fixed; guest MM audio engine off

- **Bounce:** every MM->OOT return sent Link straight back to South Clock Town. The return load runs `OnLoadGame`,
  whose entrance-rando handler recomputes the savewarp (`Entrance_SetSavewarpEntrance` ->
  `Entrance_OverrideNextIndex`), and `Combo_OOT_CrossRedirect` treated that COMPUTED savewarp as walking through a
  crossed door whenever the savewarp spawn (adult: 0x1F9) is crossed in the seed. Now a savewarp never crosses games
  (`Combo_OOT_CrossSuppress` around `Entrance_SetSavewarpEntrance`, logged), and the combo return path drops any cross
  switch requested during the load (`Combo_CancelPendingCrossSwitch`). Verified with the owner's seed/save through a
  full OOT->MM->OOT round trip (`COMBO_DEBUG_RETURN=0,0x433` + `COMBO_DEBUG_CROSS` + `COMBO_DEBUG_MM_RETURN`).
- **Audio:** the B-M7 guest MM engine (MM's sound engine rendered beside OOT's and mixed) crackled; a lock-free
  ring-buffer rework added latency. Owner ruling: no second engine — MM's form sounds will be NATIVELY IMPORTED into
  OOT's audio engine (MM's samples + sound definitions as extra banks, like sm64coopdx character banks). Until then the
  guest engine is off (`gCombo.Audio.GuestEngine`, default 0) and the forms use OOT's sounds.

## Form attacks react as in MM (CrossDamageMap, 2026-11-13, branch feat/form-damage-tables)

**Why:** owner, "make sure deku spin actually stuns some enemies instead of damaging them … every attack should
behave the same way" + the 1:1 MM rule. OOT's damage tables index one OOT damage bit, so every form attack made
OOT enemies react as to the OOT weapon it borrowed (Deku spin = Kokiri slash, Goron punch = hammer, …).

**Vendored-tree changes (preserve on merges):**
- `soh/include/z64collision_check.h`: `ColliderTouch` gains `comboMmDmg` / `comboMmAtDamage` in its padding (size
  stays 8); `Collider_SetTouch` copies them.
- `soh/src/code/z_collision_check.c` (fenced `COMBO_BUILD`): MM's no-register rule in `CollisionCheck_SetATvsAC`,
  MM damage + the OOT actor's effect code for MM's reaction class in `CollisionCheck_ApplyDamage`, the opt-in mask
  rule in `CollisionCheck_NoSharedFlags` (current AC collider tracked in `CollisionCheck_AC`), the variant picker
  (Wolfos / White Wolfos, Iron Knuckle armour, Big Poe) and the boss rule (Zora barrier passes through OOT bosses).
- Tags set in `z_player.c` (form attacks; OOT swings clear them in `func_80837918`),
  `z_en_boom_combo_fins.c`, `z_en_arrow_combo_bubble.c`, `z_en_bom_combo_keg.c` (Powder Keg, Blast Mask bomb).
- Combo-owned: `combo/rando/CrossDamageTags.h`, `combo/rando/CrossDamageMap.h` (GENERATED by
  `scripts/combo/gen-cross-damage-map.py` from MM's sources — rerun it after an MM merge that touches enemy tables).

Test hook: `COMBO_TEST_ENEMY="<actorId>,<params>,<dist>,<frame>"` (env, `Combo_HarnessEnv`) spawns an enemy in front
of Link and traces its health / colour filter / damageEffect; `COMBO_DEBUG_CROSSDMG` traces every mapped hit.
Reference: docs/combo/forms-audit.md §6.

## Rule-changing switches, all off by default (ComboShip Ultimate)

Features that change the rules of play are off until the player turns them on in the combo menu, next to
`gCombo.Forms.InHyrule` and `gCombo.Forms.ItemAnalogs`:

- `gCombo.Shared.HealthMagicAmmo` (play-time CVar, not in the seed): one health bar, magic meter and ammo count
  for both games, Double Defense shared, each heart piece or container worth half
  (`combo/ComboSharedHealth.h`). With it off the shared state is cleared every frame and the launcher skips the
  heart and ammo conversions of cross-delivered items. Seed generation and logic never read it; logic still counts
  every heart at full value, so with it on a check that needs many hearts can need more than logic assumed.
  Each game holds the state of the last save it read (the file select reads every slot at boot), so a new file resets
  it in both games and drops `combo.health` from its container (`Combo_OnOOTSaveInit`, as for the Bottle Shelf);
  without that a file made in an erased slot took over the erased file's hearts (#30). Off in a back-to-back slot
  (`docs/deviations/back2back.md`).
  The state each game holds belongs to the slot it came from (`combo/ComboSharedHealthSlots.h`, tested by
  `comboSharedHealthSlotsTest`). A save read keeps the live state, and refreshes the container from it, only when the
  slot read is the one the game in play took it from (the magic-desync rule: MM reads its save during play). A read of
  any other slot hands the reader that slot's own `combo.health`, and a write or a game switch stores the state only
  into its own slot. An erase or a copy onto a slot forgets it. Before this, the boot reads gave slots 1 and 2 slot 0's
  hearts in the cache, and a slot loaded after another was read, or after an MM session ended on the file select,
  played with that other slot's hearts.
  At half value a Heart Container is half a heart: the bar gains a heart at every second container, or at the first
  one when the pause screen's piece meter already shows half a heart, and the get-item text still says one heart
  (#39). Each game logs every heart item counted and every state it takes (`[ComboShip] shared hearts, ...`, with
  what its own save held), because the launcher's lines about the state go to stdout, not to the log file. Tested
  by `comboSharedHealthTest`.
  The other game's ammo items (on this game's buttons and its face of this game's pause menu) show the shared count
  as that game will show it on arrival, `ComboHealth::DormantAmmo`; OOT's Slingshot fired in Termina spends from the
  shared seeds (`SpendDormantAmmo`). With it off they show, and the Slingshot spends, OOT's own save, written at the
  switch back before OOT reloads it (`Combo_TerminaPersistDormantSave`).
  Ship of Harkinian's Infinite Upgrades (owner 2026-11-25: "having the infinite stick bag in OoT doesnt carry over to
  termina with shared items"): OOT's `RAND_INF_HAS_INFINITE_*` flags are read live from OOT's resident save
  (`SOH_ComboInfiniteMask`); nothing is stored in MM's save. MM's own bag, meter or wallet is infinite when OOT's is
  and the two games hold one of it (`ComboHealth::MmShareInfinite`): with this switch on for the ammo and the meter,
  or through the Shared Items family (bow → quiver, bomb bag, bombchu bag, magic, wallet → rupees). MM then refills
  it every frame as SoH does in Hyrule and hides its count on the C buttons, the D-pad and the pause menu (the B
  button keeps it for minigames). OOT's own items used in Termina (OOT's bag) are infinite whenever OOT's bag is.
  Sticks and nuts have no Shared Items family, so without this switch MM's own sticks and nuts stay MM's. 2S2H has
  no Infinite Upgrades of its own yet (its menu entry is a "Coming Soon" placeholder), so nothing goes the other way.
- `gCombo.Rando.FormLogicCredit` (seed-bound, stored as `formLogicCredit`): logic may credit MM's Zora and Goron
  Masks as Hyrule abilities (`ComboFormCredit` in `logic.cpp`). Off: no seed ever requires a form's ability.
  The launcher pushes the setting with `SOH_SetComboFormLogicCredit` before each oracle pass; a seed without the
  key was generated without credit.
- `gCombo.LinkSettings` (the camera / ocarina-stick link between the two games' settings) defaults to off.

## Master Quest dungeons in combo seeds (ComboShip Ultimate)

SoH's `FinalizeSettings` rolls the MQ dungeons from the shared rando RNG, which the combo paths never seed, and it runs
on every prep: each generation attempt (`SOH_PrepRandoContext`), the oracle's lazy init (`EnsureOracleInit`, once per
process) and every reload. Without the fix the set that logic was filled against could differ from the one the reload
(and so the new save, which stores the context's set) used.

- The set is pinned in `soh/soh/Enhancements/randomizer/ComboMasterQuest.cpp`. `SOH_SetComboRandoSeed` unpins;
  `SOH_DumpRandoStaticData` pins the roll its prep made, so the oracle's later `FinalizeSettings` reuses it;
  `Context::FinalizeSettings` applies the pinned set right after its own roll (`RSK_MQ_DUNGEON_COUNT` follows it).
- The seed stores it as `masterQuestDungeons`, an array of dungeon names (native SoH's spoiler key and format). A
  reload and the `comborando` validator push it with `SOH_SetComboMasterQuestDungeons` after the seed push. A seed
  without the key pushes nothing and rolls as before.
- With only one of `oot.o2r` / `oot-mq.o2r` loaded, `FinalizeSettings` forces vanilla or all-MQ (as native SoH does) and
  the stored set is ignored with a warning; the headless validator picks the archives from the files on disk.
- The OOT save stores its own MQ set (`SaveManager.cpp`, `masterQuestDungeons`), so a slot keeps the layout it was
  created with.
- `ResourceMgr_GetResourceByNameHandlingMQ` rewrites `/nonmq/` to `/mq/` while OOT is in an MQ scene. Routed foreign
  assets (`__OTR__@mm:`) are objects, animations and audio, none of which have a `/nonmq/` component, and routed
  display lists resolve through `CrossRMRegistry` directly in the interpreter. MM's own scene paths do contain
  `/nonmq/`, so a soh-side caller that loaded an MM scene or room asset would be rewritten; none exists.

## Save modes: vanilla OoT and Majora's Mask (ComboShip Ultimate)

A save slot has a mode, stored in its `file{N}.combosav` container as `combo.mode`
(`combo/rando/ComboMode.h`):

```json
"mode": { "game": "ootmm" | "oot" | "mm", "kind": "rando" | "vanilla", "quest": "normal" | "mq" }
```

- An absent key is a combo randomizer slot, exactly as before the setting. A vanilla `ootmm` is read as a randomizer
  slot (a vanilla save has one game), unless it is marked `"sequential": true`: that is a back-to-back slot, both games
  in one slot ([`back2back.md`](back2back.md)). A vanilla Majora's Mask slot is `{ "game": "mm", "kind": "vanilla" }`
  (`ComboMode::VanillaMm()`, `IsVanillaMm()`).
- A new randomizer slot records `game` from its seed's `games` (the Games setting). `quest` only means something for a
  vanilla OoT slot.
- The launcher's helpers: `Combo_GetSlotMode(slot)` and `Combo_SetSlotMode(slot, mode)` for a slot's stored mode, and
  `g_activeMode` for the loaded slot (set by `LoadComboCompletion`). A copied slot copies its mode; an erased slot
  loses it. Presets are CVars and never touch a slot: the mode is written only by `Combo_SetSlotMode`, at creation.

### The quest carousel is the picker

Under `COMBO_BUILD` the OoT file select offers Normal, Master Quest, Randomizer and Majora's Mask, in that order
(`z_file_choose.c`, `SohFileSelect_IsQuestHidden`). Normal needs `oot.o2r` and Master Quest needs `oot-mq.o2r`
(`ResourceMgr_GameHasOriginal` / `ResourceMgr_GameHasMasterQuest`, plus SoH's own File Select "Hide" options);
Randomizer and Majora's Mask are always offered, and Randomizer is the default selection. Boss Rush and Speedrun stay
out. `Sram_InitSave` no longer forces the randomizer quest. The launcher reads the new save's quest with
`SOH_GetNewSaveQuest` inside the new-save callback, and `Combo_OnOOTSaveInit` branches on it.

The fourth choice is `QUEST_COMBO_MM` (6, `soh/include/z64save.h`), a value that exists only in the file select's
`questType[]` and in `gComboNewSaveQuest` (what `SOH_GetNewSaveQuest` returns). It never reaches
`gSaveContext.ship.quest.id`: `QUEST_SAVE_ID()` stores the OoT half of the slot as a Normal Quest file, so no SoH code
sees a quest it doesn't know, and the OoT half of a vanilla MM slot is a plain vanilla save that is never played.
Normal and Master Quest are still `QUEST_NORMAL` and `QUEST_MASTER`; the carousel steps over 3-5 (hidden).

### A vanilla OoT slot

- `Combo_InitVanillaOotSlot`: no seed is bound, no MM save is made (`MM_InitRandoSaveFile` is never called), the
  container's `mm`, `combo.rando`, completion, shared health, bottle shelf and link state are dropped, and the mode is
  stored. A pending seed stays pending for the next randomizer slot.
- `Combo_OnOOTSaveLoad`: `LoadComboCompletion` runs first and resets every seed-bound launcher global (completion
  latches, goal, starting game, shared mask, unified inventory, games, mode) from the slot, then pushes them to both
  DLLs. A vanilla slot then clears the foreign map, hints and crossed doors a combo slot pushed (`SOH_/MM_LoadComboRando`
  with null), skips the MM save peek, and releases the launcher's claim on MM's dormant memory
  (`g_MmSaveInMemorySlot = -1`). Loading a combo slot afterwards repeats its normal path and re-reads its MM save.
- A vanilla slot plays its mode's game (`g_comboGames = oot`), so every refusal of the Games setting applies: the Mask
  Shop, the Clock Tower, the owl warp, warp songs, `Combo_RequestCrossSwitch`, `DeliverCrossItem`, the merged pause
  faces, shared health, Shared Items and Unified Inventory. The final boss alone finishes the run (vanilla credits).
- Forms: in a randomizer save `gCombo.Forms.InHyrule` decides, as before. In a vanilla save the separate
  `gCombo.Forms.InVanillaOot` (default off, "Transformations in vanilla OoT" in the combo menu) decides, so OoT's
  Goron and Zora Masks are plain masks unless the player turns it on (`Combo_FormsAllowed`). On every save load a form
  or worn MM mask left by the previous slot is dropped when the new save doesn't allow forms.
- Master Quest: the save's `isMasterQuest` comes from the chosen quest and `IsSceneMasterQuest` follows it. The seed's
  pinned MQ set (`ComboMasterQuest.cpp`) only feeds the randomizer context and is not read for a vanilla slot.
- Enhancements, cosmetics and mods are CVars and archives, so they apply to a vanilla slot unchanged.
- Two combo play changes that need no seed are gated on `IS_RANDO`, so a vanilla slot plays like stock SoH: the one
  button layout for both ages (`Inventory_SwapAgeEquipment`, `z_parameter.c`) and Start fast-forwarding cutscenes
  (`Combo_CutsceneFastForward`, `z_play.c`). Randomizer saves, combo or one-game, keep both. The rupee clamp in
  `Rupees_ChangeBy` and `Interface_Update` stays on for every save: it is a crash guard, not a rule change.
- Everything else under `COMBO_BUILD` that reaches the play loop is keyed to MM content (forms, foreign items and
  masks, MM attacks, Pictograph Box, Powder Keg) or to the Games and Shared settings, which a vanilla slot turns off.
  The ROM-sample read in `audio_load.c` is an audio fix and stays on for every save.

Not changed: Anchor. A vanilla slot has no cross items, and the launcher still pumps Anchor packets into MM's dormant
save, which can belong to another slot.

### A vanilla Majora's Mask slot

- Creation: `Combo_InitVanillaMmSlot` shares `Combo_InitVanillaSlot` with the OoT one (drops the seed and shared state,
  stores the mode, `LoadComboCompletion`, clears the foreign map), then `MM_InitVanillaSaveFile`
  (`BenPort.cpp`) -> `SaveManager_InitVanillaNewSaveForSlot` (`SaveManager.cpp`): `Sram_InitNewSave`, the OoT-entered
  name, a valid `newf`, `SAVETYPE_VANILLA`, and nothing granted. This is what MM's own file select writes
  (`Sram_InitSave`); its `OnSaveInit` hooks are not run, since they turn a file into a randomizer save when
  `gRando.Enabled` is set. The slot's last game is set to MM, so the OoT load that follows creation goes straight into
  MM (`Combo_OnOOTSaveLoad` -> `Combo_ResumeMMIfLastSavedThere`). Both ROMs are still needed.
- The launcher tells MM which kind of MM save the loaded slot has (`MM_SetComboVanillaSlot`, pushed by
  `LoadComboCompletion`), and `Combo_LoadMMSaveFile`'s save-type check expects `SAVETYPE_VANILLA` then, `SAVETYPE_RANDO`
  otherwise. A vanilla MM save has `IS_RANDO` false, so no randomizer hook is registered when MM fires `OnSaveLoad`.
- First arrival (`title_setup.c`, `Combo_StartVanillaOpening` in `z_sram_NES.c`): a vanilla slot whose opening
  (`isFirstCycle`, "opening_flag") hasn't been played starts the way `Sram_OpenSave` starts a new file, at
  `ENTRANCE(CUTSCENE, 0)`. 2S2H's own Skip Intro Sequence hook then sends it to South Clock Town as it does anywhere;
  with the enhancement off MM's intro plays. After the opening, and for owl saves, the usual combo arrival applies.
  Not run: whether the intro plays correctly under the hot-swap launcher.
- Nothing crosses from Hyrule (`Combo_HandOffToMM`, `Combo_HandOffToOot`): adult Link, the Link-state push, the OoT
  form, mask and button layout and shared health are cleared or skipped, in both directions. MM's own forms stay. The
  watched-transformation merge with the shared record (`ComboSharedHealth.cpp`) now skips a one-game slot, since the
  record can hold another slot's. The Games gates (Clock Tower, owl warp, warp songs, merged pause, shared health,
  Lost Woods link) apply as for any MM-only slot.
- Reset or an owl-save quit returns to OoT's file select, as MM-start seeds do.
- Loading in either order (combo, vanilla OoT, vanilla MM): `LoadComboCompletion` resets the per-slot launcher state
  and re-pushes the mode and kind first; a vanilla slot clears the foreign map and doesn't peek MM's save.

### Slot labels

The OoT file select draws the mode on each file in the small quest label box (the disk label drawn for MQ, rando and
speedrun files): `COMBO` combo randomizer, `OOTR` OoT randomizer, `MMR` MM randomizer, `MQ` OoT Master Quest,
`MM` vanilla Majora's Mask; a vanilla Normal Quest file has none. The launcher answers per file through
`SOH_SetSlotModeLabelCallback` (`ComboModeLabel`, static strings); the box fits about four capitals, and longer text
shrinks to fit. A vanilla MM slot's hearts, deaths and quest items on the file select are the empty OoT half's, not
MM's.

## Lost Woods link (ComboShip Ultimate)

An optional walk between the two games. While it is on it is the only way across: the Mask Shop / Clock Tower portal
is off (below). With it off, that portal is ComboShip's original.

It is a seed setting. `gCombo.LostWoodsLink` ("Lost Woods link (OoT <-> Termina)", Combo menu, Generate page, in the
Unified Inventory group) is the choice for the next seed, default on (`kDefault`). Generation stores it as the top-level
`lostWoodsLink` (a bool, `kSeedKey`) next to `games`, and the runtime reads it back from the slot's baked `combo.rando`:
the launcher pushes it to both DLLs (`SOH_SetComboLostWoodsLink`, `MM_SetComboLostWoodsLink`) on slot load, on seed
reload and after each generation, and the walk never reads the CVar. One-game seeds and every vanilla slot (always one
game) store and play it off (`Combo_LostWoodsLinkOn()` also requires `Combo_GamesSolo()` to be false). A seed with no
`lostWoodsLink` key (made before the link was a setting) is played with the link on, the default when it shipped
(`kPlayedWhenSeedLacksKey`), but reloaded and validated with the shaping it was made with (`kModelledWhenSeedLacksKey`,
off), so its pool and settings do not change. Presets carry the CVar through the `gCombo.` prefix
(`combo/ComboPresetScope.h`). Shared constants: `combo/rando/ComboLostWoodsLink.h`.

**Logic.** The generator's OOT->MM gate is one bit, `Combo_SOH_Rando_GetPortalOpen`: the OOT oracle's access to a
portal region at either age (`OTRGlobals.cpp`). `Rando::ComboPortalRegion()` (`logic.cpp`) names that region:
- Link off: `RR_MARKET_MASK_SHOP`, behind the Market's child, day and Mask Shop Key door (`market.cpp`). Unchanged.
- Link on: `RR_THE_LOST_WOODS`, the room-0 hub Kokiri Forest's south exit leads to (the region the north wrong turn is
  in), at any age. Its access is whatever the region graph says, so entrance shuffle that moves Kokiri Forest, the Lost
  Woods entrances or the Goron City and Zora's River shortcuts moves the portal with it; nothing is a fixed path. The
  Mask Shop Key, the Market door's child and day conditions no longer matter for crossing. `RR_MARKET_MASK_SHOP` is an
  ordinary shop interior: its mask borrowing event (`LOGIC_CAN_BORROW_MASKS`) is reachable, which in a link-off combo
  seed it effectively never was.
- The same region serves everything that asked "can OOT reach Termina": the MM gate in the fill
  (`CrossWorldRando.h`, `ComboPlaythrough.h`), the teleport-song pads (`Logic::ComboCrossWarp`) and the MM-start
  re-entry assertion (`ootClosedFixpoint(placements, {}).portalOpen`, "a player who strays into OOT with nothing can
  walk back in"). MM->OOT needs no region of its own in logic: OOT is always rooted at its own start, and arriving
  at the hub is a place OOT's graph already contains.
- The Mask Shop Key still stays inside OOT (`fill.cpp`, assumed-fill in OOT) in both modes.
- MM start (`FinalizeSettings`, `gComboStartingGameMM` with `gComboLostWoodsLink`): Child age is still forced. The
  forest stays as set (Closed is no longer forced to Closed Deku: the hub is on the forest's side of the gate), the
  Mask Shop key and entrance exclusions are not forced (that key opens an ordinary shop), and `RSK_SHUFFLE_CLIMB` is
  forced off, because Kokiri Forest's ledge to the Lost Woods needs Climb and an itemless child must reach the hub. The
  options grey out accordingly (`SOH_RefreshComboStartingGameUI`).
- `comborando`: generation takes `--lost-woods-link` / `--no-lost-woods-link` (else the menu CVar, default on; a solo
  seed has none) and writes `lostWoodsLink`; `--playthrough` reads it from the spoiler.

The route:
- OoT Lost Woods, room 0, the north wrong turn (scene collision polygon 48, floor triangle (-60,0,-400) (60,0,-400)
  (0,0,-800); the surface type is shared with a second polygon, so the index is the key) -> MM `Z2_LOST_WOODS` spawn 0.
  A stump (MM's `gKeikokuDemoTallTreeCutDL`, scale 0.05, solid: a 13 by 110 collision cylinder) marks the tunnel while the link is
  on. It stands on the hub floor at (-120,0,-110), in front of the mouth (the opening in the wall at z -200), left of
  the walk from the Kokiri Forest arrival: 80 units from the nearest wall (collision polygon 151, the x -200 side; 90
  from the wall at z -200), floor y 0 (polygon 195). The old spot (-90,0,-380) was inside the tunnel's wall (polygon 64).
- MM Lost Woods, east exit (the sky drop to Before Clock Town) -> Clock Tower spawn 0, the far end of the twisting
  corridor at (11,-296,-2317), facing up the corridor (yaw 0, start mode D: Link walks forward a few frames, away from
  the exit polygons 63 units behind him). The spawn's entrance script (script 4, "always", no chained entrance) is
  skipped for this arrival only. INSIDETOWER switch0 bit 0 (the Happy Mask Salesman) is set in the cycle and the
  permanent flags. Link never enters Before Clock Town: its Butler area needs the Deku Mask.
- Clock Tower, the corridor's far end (exit 1, polygons 551 and 552, normally to Before Clock Town spawn 1) -> OoT
  entrance 0x1B1 (Lost Woods spawn 3, the north tunnel mouth), age kept.
- The Clock Tower hall: the two stone door leaves (`BG_CTOWER_ROT` params 1 and 2) are killed at init, so the hall opens
  onto the twisting corridor. Clock Town's door now ends in the hall (owner decision 2026-11-24).
  `kClockTowerEntryStaysInMm` in `ComboLostWoodsLink.cpp` turns that back into today's behaviour (spawn 1 goes straight
  to OoT). The Happy Mask Salesman is left as in vanilla: Link talks to him, and the 2S2H rando's changes to him (the
  Song of Healing check) apply.
- The Market's Mask Shop door leads into OoT's own Mask Shop, which works as in vanilla and in the rando (mask
  borrowing, `VB_HAPPY_MASK_SHOP_CHECK_SOLD_OUT` under `MaskSelect`). ComboShip's switch to MM on entering the shop
  (`SCENE_HAPPY_MASK_SHOP` in the `OnSceneInit` hook in `OTRGlobals.cpp`) is skipped. The shop's sign check stays
  unregistered (`ShuffleSigns.cpp`), so it is not a randomized check.
- Link off: the Mask Shop door and the Clock Tower spawn 1 are the portal, unchanged, and logic gates Termina on the
  Mask Shop.

Hooks:
- `z_player.c` (OoT) `Player_HandleExitsAndVoids`: `COMBO_LOST_WOODS_LINK_EXIT` before `Entrance_OverrideNextIndex`, so
  the entrance tracker and the cross-entrance redirect never see Kokiri Forest's 0x286. Returns through
  `Combo_OOT_LostWoodsLinkExit` -> `Combo_RequestCrossSwitch(0xC400)`.
- `z_eventmgr.c` (MM) `CutsceneManager_FindEntranceCsId`: no entrance cutscene for an arrival from OoT at Lost Woods
  spawn 0 (`gComboCrossArrival`), nor for the arrival at Clock Tower spawn 0 from the Lost Woods east exit (a flag the
  exit sets and the next scene init clears). The intro actors (Skull Kid, Epona, Tatl) kill themselves when no cutscene
  plays. The Song of Time flashback (spawn 1) and MM's own intro are untouched.
- `ComboEntrances.cpp` `Combo_MM_RedirectExit` (MM): the link's rewrite comes first and is final, so Cross-Game
  Entrances (WomboComboShip) never rewrite the link's own switches. Neither MM graph (no Lost Woods or Before Clock Town
  region) nor the Clock Tower scenes (`kFixedScenes`) are shuffled. The east exit returns the Clock Tower spawn 0
  entrance; the corridor's far end calls `Combo_RequestCrossSwitch` and returns its own destination (OoT arrival 0x1B1
  carries bit 0x10000, which keeps OoT from overriding it).
- `BenPort.cpp` (MM): the Clock Tower spawn-1 portal is skipped while the link keeps Link in the hall;
  `Combo_RequestPortalReturn` is the portal request.
- `OTRGlobals.cpp` (OoT) `OnSceneInit`: the Mask Shop switch asks `Combo_OOT_LostWoodsLinkKeepsMaskShop` first.
- `mm/2s2h/Rando/MiscBehavior/ComboLostWoodsLink.cpp`: the `OnSceneInit` and `OnActorInit` (stone doors) hooks. `soh/soh/Enhancements/randomizer/ComboLostWoodsLink.cpp`: the
  marker actor (registered in ActorDB like `Obj_Aqua`) and its `OnSceneSpawnActors` spawn.

## Release checks on boss kill (Ship2Ship, v0.1.3)

Owner, 2026-11-25: "during a rando, if a game (MM or OoT)'s boss is beaten (majora's or Ganon) that game's checks are
released and given to the player (and later, the AP)."

**The setting.** `gCombo.ReleaseOnBossKill`, off by default, a combo box in the combo menu's Randomizer panel, under
Goal, with three values (Ship2Ship 0.3.1; it was a checkbox, so 0 and 1 keep their meaning): 0 Off; 1 Per game, as
described here; 2 Both bosses, where nothing is released until both Ganon and Majora are beaten, and then every remaining
check of both games is, in one go and silent, with one notification for the lot (`Combo_ReleaseBothGames`, through
`SOH_ReleaseAllRemainingChecks` and `MM_ReleaseAllRemainingChecks`, which need only the launcher's slot, so the dormant game
is released too). The rules are in `combo/ComboRelease.h` (`PlanRelease`, unit-tested by `comboReleaseTest`); the record
they read is the container's `combo.completion` (which bosses are down) and `combo.released` (which games are released),
both saved already, so a save made between the two kills works after a reload and nothing is released twice. A one-game seed
needs its own boss only. It is a play-time CVar, not a seed setting: no seed field, no format change, no `COMBO_RELEASE_VERSION` change,
so a seed already in play has it. It sits outside `gCombo.Rando.*` on purpose (that prefix is seed-bound, applied only
at the file select); `combo/ComboPresetScope.h` already carries it as a preset key through the `gCombo.` prefix.

**The trigger.** `Combo_OnFinalBossDefeated` (`combo/ComboShip.cpp`) already runs when Ganon or Majora dies. With the
setting on and the game not yet released, it queues a release (`g_releasePending[game]`); the boss reports from inside
its own death cutscene, and items given there would land mid-frame. `Combo_SharedTick` (the per-frame seam both games
call) drains the queue through `Combo_DrainBossRelease` on the played game's thread, once the other game's save is
resident for the items that go to it (a one-game seed needs no other save). The setting is read at the kill, so turning
it on after the kill does nothing.

**The entry point.** `Combo_ReleaseGameChecks(game, reason)` in the launcher: the one function a kill calls today and
Archipelago can call later. Each game exports the giver: `SOH_ReleaseRemainingChecks`
(`soh/soh/Enhancements/randomizer/ComboReleaseChecks.cpp`) and `MM_ReleaseRemainingChecks`
(`mm/2s2h/Rando/MiscBehavior/ComboReleaseChecks.cpp`). Both return the count, or `ComboRelease::kCannotRelease` (-1)
when no rando save is loaded. The names, the CVar and the container key are in `combo/ComboRelease.h`.

**The collecting half.** Owner, 2026-11-25: "when releasing all the checks after beating one of the games, all of that
games checks from the other game should count as collected like an AP game". As Archipelago collects a finished world's
items out of the other worlds, a release of one game also collects that game's items still lying in the other game's
checks, so no check anywhere holds an item of a finished game and both trackers count those checks collected.
- A release arms `g_collectPending[game]`. On the next tick `Combo_DrainReleaseCollect` (in `Combo_SharedTick`, after
  the release drain) runs `Combo_CollectReleasedGame`, which calls the other game's collector (`Combo_ReleaseCollector`)
  inside both save batches: `MM_ReleaseForeignChecks(slot)` for an OoT release, `SOH_ReleaseForeignChecks(slot)` for an
  MM release. It waits, as the release drain does, for MM's save to be the slot's. A one-game seed has no other game
  and drops it.
- `LoadComboCompletion` arms it again for every game the container marks released, on every file load. So a game
  released by v0.1.3 (which had no collecting half) is collected the first time the file is loaded, and a collect that
  could not run is retried at the next load. Run again, it finds nothing left and writes nothing.
- Each takes the remaining checks (the same test as the giver's) whose item is the sentinel for the other game's item
  (`RI_COMBO_FOREIGN` / `RG_COMBO_FOREIGN`) and releases them exactly as the giver releases a foreign check: marked
  collected (OoT: unskipped, and the world pickup spent), the item sent home through `DeliverCrossItem` and the Anchor
  cross-item broadcast, a trap sent nowhere. No notification: the release's one message stays the only one.
- The collector runs on the played game's thread. After a kill its game is dormant: MM's on OoT's thread after Ganon,
  OoT's on MM's thread after Majora. That is the
  dormant cross-grant situation (`MM_GrantCrossItem`, `SOH_GrantCrossItem`): MM's resident save is written through its
  batch (`SaveManager_SaveCurrentForCombo`), OoT's through `Combo_PersistOOT` (a full save, so the tracker writes
  `RCSHOW_SAVED`; OoT reloads its save from disk when Link comes back). With no OoT play state, only the saved scene
  flags are set. The drain already waits for MM's save to be resident; OoT's save is resident from the file select on.
- The flag setters still fire OoT's flag hooks. One of them needs the play state: with adult trade shuffle on, spending
  the Broken Sword or Eyedrops trade consumes that trade item through `Inventory_ReplaceItem`, which reloads a C-button
  icon through `play` (`RandomizerOnFlagSetHandler`, `hook_handlers.cpp`). With no play state it now replaces the item
  through Anchor's dormant helper `Anchor_DormantReplaceItem` (the icons reload with the next scene).
- Each collector checks that its resident save is the launcher's slot and returns `kCannotRelease` otherwise; the
  launcher logs that, and the next file load tries again.
- The items the collect gives are save-direct gives, which poke no Shared Items reconcile on OoT's side, so the launcher
  arms one (`g_sharedReconcilePending`).

**Archipelago (owner, 2026-12-01: it is a setting, not our call).** The setting works in Archipelago files like any other.
The client reports every obtained check (`ObtainedLocations`), and a release marks them obtained, so the checks of the
released game are sent to the server and other players get their items; the room's own release rules are not ours to
second-guess. Per game releases every remaining location of the game, whatever it holds: this slot's own items, this slot's
items of the other game, and other players' items, which only get marked (`ComboRelease::WhatAReleaseGives`, shared by both
games and unit-tested). Traps are skipped: this slot's own is marked and never sprung, and another player's (the item class
`trap` the seed carries, `ForeignItem::apTrap`, never the name) stays unchecked, for the player to pick up by hand.
One thing is different there: the collecting half takes the other game's checks by the foreign-item
sentinel, which in an Archipelago seed is also what another player's item is. It now leaves those alone
(`ComboRelease::CollectedWithTheReleasedGame`, with `HoldsOtherPlayersItem` in each game), so beating Majora per game does
not send the Ocarina of Time checks that hold another player's items; only this slot's own Majora's Mask items there are
collected. A normal combo seed has no `ap` entries, so it behaves as before. Both bosses releases every remaining check of
both games, other players' items included, which is the point of that mode.

**Idempotence.** The container holds `combo.released = {"oot": bool, "mm": bool}`, set after a release and read back
with the completion on every file load (`LoadComboCompletion`). A new key in the existing `combo` section: no save
version, no seed field. A game releases at most once per file. Running it again would find every check collected and
give nothing, but the marker also stops the notification and the scan. A vanilla slot (`g_activeMode.IsVanilla()`)
releases nothing.

**What counts as a remaining check**, in the same terms the game's own tracker uses:
- OoT: `CheckTracker::IsCheckShuffled(rc)` (shuffled, and shown in the tracker for this seed's settings: shops, scrubs,
  Skulltulas, cows... only when shuffled), not excluded, a placed item (`!= RG_NONE`), and `!HasObtained()`
  (`RCSHOW_COLLECTED` or `RCSHOW_SAVED`). The check the item queue is giving this frame (`OOT_GetQueuedDrawCheck`) is
  left to it.
- MM: `RANDO_SAVE_CHECKS[rc].shuffled && !obtained`, minus a check already flagged `eligible` (the `CheckQueue` is about
  to give it).

**Giving the items.** No get-item cutscene, no textbox, no per-item toast.
- OoT: the check is set `RCSHOW_COLLECTED`, then its item is resolved right then (`Context::GetFinalGIEntry`, so
  progressive items come out in order against the live save) and given by `Combo_GiveResolvedOOT`, the save-direct give
  that cross-game grants and Anchor use (`OTRGlobals.cpp`, no longer `static`).
- MM: the item is resolved with `Rando::ConvertItem` and `CurrentJunkItem` while the check is still unobtained, as
  `CheckQueue` resolves a pickup's; then the check is marked `obtained`, `cycleObtained`, not `eligible`; then the item
  is given by `Combo_MM_GiveDormantResolved`, the same save-direct give. The order is `ComboRelease::ReleaseOneCheck`
  (unit-tested by `comboReleaseTest`). Up to Ship2Ship 0.3.2 the check was marked first, and `IsItemObtainable` reads
  the item of an obtained check as already given, so every heart piece, heart container, small key, stray fairy (not
  Clock Town's), Swamp or Ocean token, bottle, Saria's Song, Triforce piece and progressive item (sword, bow, bomb bag,
  wallet, magic, lullaby, clock) that a release or an Archipelago catch-up gave from an MM check came out as junk.
  OoT's resolution reads only the item's obtainability, not the check's, so its order was never a problem.
- An item of the other game (OoT's `RG_COMBO_FOREIGN`, MM's `RI_COMBO_FOREIGN`) goes through the existing foreign-check
  path without its toast: `gComboCrossDeliver` / `gMMComboCrossDeliver` (the launcher's `DeliverCrossItem`, which
  handles shared vitals and de-duplicates by check name) and the Anchor cross-item broadcast.
- Shared Items: MM's give pokes `gMMComboSharedChanged` itself; the OoT release pokes `gComboSharedChanged` once at the
  end, so the launcher's next tick reconciles the tiers. The Triforce counters poke as for any grant.
- Traps (`RG_ICE_TRAP`, `RI_TRAP`, and a foreign item with `trap` set) are marked collected and never given, sprung or
  sent.

**The world pickup is spent too (OoT).** After marking a check collected, `SpendWorldPickup` sets the flag the check's own
pickup tests (its `SpoilerCollectionCheck`, the same one the tracker reads back in `ComboCheckFlagObtained`), so the chest,
Skulltula, collectible, NPC gift, scrub, cow or shop slot in the world gives nothing again:
- chest and collectible: `gSaveContext.sceneFlags[scene].chest` / `.collect`. If that scene is the one being played the live
  flag is set too, through the game's `Flags_SetTreasure` / `Flags_SetCollectible` (the game writes the live flags back on
  leaving the scene). Collectible flags from 0x20 up are the game's one-visit `tempCollect`: only the live flag, and only
  in the current scene.
- Skulltula: `SET_GS_FLAGS(scene, flag)`.
- `eventChkInf`, `itemGetInf`, `infTable`: `Flags_SetEventChkInf` / `Flags_SetItemGetInf` / `Flags_SetInfTable`.
- `randomizerInf` (shops, cows, scrubs' and others' randomizer flags, beehives, pots...): `Flags_SetRandomizerInf` on
  `Randomizer::GetRandomizerInfFromCheck(rc)`.
- Traps and foreign checks are spent the same way; only their item is never given.
The flag setters fire the game's flag hooks, so Anchor teammates get the flags as well. A check whose kind is not mapped
(`SPOILER_CHK_NONE`, the gravedigger type, or a `randomizerInf` check with no flag) is logged by name at release time and
its pickup may still give once more. A pickup already spawned in the scene being played stays as it is until the scene
reloads.

**The world pickup (MM)** needed no flag writes: 2S2H treats an `obtained` check as spent when the item is given. A second
collection of a released check goes through `Rando::ConvertItem(item, rc)` (`mm/2s2h/Rando/ConvertItem.cpp:729`, via
`IsItemObtainable`, `:232`), which turns it into junk when the check is `obtained` for heart pieces and containers
(`:387`), progressive items, wallets, swords, small keys, stray fairies, Skulltula tokens, songs,
clock items and Triforce pieces, and when the item is already owned for masks and the rest. The `CheckQueue` give lambda
(`CheckQueue.cpp` `.giveItem`) calls it, and the foreign branch only delivers the first time (`wasObtained`). After a Song of
Time, `OnCycleSave.cpp` clears `cycleObtained` and the cycle flags for every check but keeps `obtained`, so a released check
is re-collectible for junk like any check collected normally; actors that test `cycleObtained` (ObjGrass, ObjTsubo and the
rest of `ActorBehavior/`) see it spent this cycle, as set by the release. A released MM trap re-collected in the world
springs once more, as any collected trap does.

**The tracker.** Every row of the released game's tracker counts as collected afterwards, traps and checks with no world
flag included.
- OoT: `SetCheckStatus(RCSHOW_COLLECTED)` per check, then one `CheckTracker::SpoilAreasFromChecks`,
  `RecalculateAllAreaTotals` and `RecalculateAvailableChecks` for the lot. The area and total counts count
  `HasObtained()` (`RCSHOW_COLLECTED` or `RCSHOW_SAVED`) or skipped, and the release's own save turns `RCSHOW_COLLECTED`
  into `RCSHOW_SAVED` on disk (`SaveTrackerData` with `fullSave`), so the counts hold after a reload whether or not the
  check has a world flag. A released check the player had skipped is unskipped, as `SetCheckCollected` does for a pickup.
- OoT rows the tracker shows and counts that are no check to release, the unshuffled shop slots under shopsanity
  (`IsVisibleInCheckTracker` shows them, `IsCheckShuffled` does not), are marked `RCSHOW_COLLECTED` too, status only
  (`MarkShownRowsCollected`). The check the item queue is giving is left to it.
- MM's tracker reads `RANDO_SAVE_CHECKS` live and counts `obtained || skipped` over the shuffled checks.

**Saves.** Each game opens its save batch for the loop (`SOH_ComboSaveBatchBegin/End` through `SaveBatch`, MM's
`ComboSaveBatch`), and the launcher holds both games' batches open around the call (`SaveBatchGuard`, now shared with
the shared-items pass), so the cross-game deliveries write each save once as well: one container write per game for
100+ checks. The OoT area spoils of released maps are folded into that save. MM's batch writes only a save something
asked for, and a released trap or Ocarina of Time item asks for none, so `MM_ReleaseRemainingChecks` asks for one itself
whenever it released anything.

**Notification.** One, from the released game: "Released 143 checks from Ocarina of Time" (or "Majora's Mask"), through
the existing `Notification::Emit` both games have.

**Anchor co-op.** Released checks sync through the same paths as pickups. OoT: each `SetCheckStatus` fires the
`OnRandoSetCheckStatus` Anchor hook, and each item is sent with `SendPacket_GiveItem`. MM: `BroadcastCheckObtainedIfFirst`.
Foreign items use the cross-item broadcast. A trap is sent to nobody. Teammates therefore get one packet per check; a
large release is a burst, and teammates' partner feeds list the non-junk finds.

**Edge cases.**
- The other game's pending queue is not touched: the cross-game items land in its resident save as any cross-grant
  does, and the collector leaves a check that game is already giving (MM `eligible`, OoT's queued check) to it.
- A check the item queue is already giving is skipped (above), so nothing is given twice.
- A bottle refill with no free bottle is dropped, as for every cross-grant (`Combo_MM_GiveDormant`,
  `Combo_GiveResolvedOOT`).

**Preserve on future merges.** `OTRGlobals.cpp` (`Combo_GiveResolvedOOT` and `Combo_PersistOOT` non-static),
`randomizer_check_tracker.cpp/.h` (`SpoilAreasFromChecks`), `combo/ComboShip.cpp` (the release block before
`Combo_OnFinalBossDefeated`, the queue in it, the collect after it, both drains in `Combo_SharedTick`, the
`LoadComboCompletion` read, the five `GetSym` lines), `combo/gui/ComboMenu.cpp` (the checkbox),
`soh/soh/Enhancements/randomizer/hook_handlers.cpp` (`ReplaceAdultTradeItem` in `RandomizerOnFlagSetHandler`). The two
`ComboReleaseChecks.cpp` files and `combo/ComboRelease.h` are combo-owned.

## 0.2.0 seed options in combo seeds (Ship2Ship, branch `ultimate/v0.2`)

The 0.2.0 merge brought four seed options and a rename (scout report `reports/2026-11-25-scout-v0.2-seed-options.md`).
The Fire Temple Goron shuffle and the new tricks and logic events needed nothing; the rest is wired as below.

- **2S2H Additional Items** (`gRando.AdditionalItems`, a JSON list of `{item, count}` in the config, not a flat CVar).
  The combo path never read it. `MM_DumpRandoStaticData` now puts the list into the `saveInfo` that `GeneratePools`
  reads, and `MM_InitRandoSaveFile` writes it into the combo spoiler (`additionalItems`) so `ApplyToSaveContext` stores
  it in the save. `MM_DumpRandoSettings` and `MM_RestoreRandoSettings` carry it like Starting Items; a snapshot without
  it clears the list, and the restore's CVar loop skips the key. The combo's junk trim (parity doc, Table 2 row 4)
  absorbs the extra items and hard-fails if native junk runs out.
- **SoH Fisherman's Hat**: `RC_FISHERMANS_HAT` now has an `rcToRandomizerInf` entry (`RCToRandInf.cpp`), so the boss
  release can spend its flag and the check tracker's read-back sees it (both go through `GetRandomizerInfFromCheck`).
  `SOH_InitRandoHeadless` registers the Hat and Fire Temple Goron locations before `InitHashMaps()`; headless skips
  `ShipInit`, which registers them in a full boot.
- **SoH Nayru's Love Uses in Termina.** SoH's rule (`ConsumableNayrusLove.cpp`: off at 0, a use per received item, a use
  spent when a cast starts with no timer running) only hooked Hyrule. In Termina `ComboOot_UseSpell` refuses the cast at
  0 uses (error sound), and `ComboMagicDark_Init` spends one use on a new cast (not on the timer-running carry-over).
  The count is OOT's save, read and spent through `SOH_ComboTermina_NayrusLoveUses` / `_SpendNayrusLove`
  (`ComboTerminaItems.cpp`; the spend marks the dormant save for writing), wrapped for MM in `ComboOotItems.cpp`. The
  HUD button count (green at the setting's value, as in Hyrule) and the Hyrule pause face show the remaining uses
  (`Combo_MmOotAmmoDigits`, `Combo_MmPauseSlotAmmo`).

## The Zora in Hyrule: Water Temple lock and lab dive (Ship2Ship, #42 and #43)

- **The Water Temple entrance lock (#42).** Lake Hylia's fish-shaped lock (`Bg_Spot06_Objects`, type 1) takes only the
  hookshot (bumper `0x80`). The fins already carry OOT's boomerang bit, so they hit everything OOT's boomerang hits;
  this lock is simply not one of those things. A row in `sCrossObjects` (`soh/src/code/z_collision_check.c`) lets the
  fins (MM `0x10`) register on it and hands it the hookshot bit, so the lock opens the gate as it does for the
  hookshot. OOT's own hookshot and boomerang carry no MM tag and are unchanged; no other form move registers on it.
  The idea is MergeShip's (sonsegajp/mergeship `32cb5880b536`, BUG-0032, which opens the lock's bumper to
  `DMG_BOOMERANG` while Link is the Zora). It goes through our table instead, so the actor file is untouched.
  Logic is unchanged: the entryway still needs the Hookshot, which the Zora keeps. The fins depend on the play-time
  "Form moves count as items" switch, which no seed stores, so logic must not credit them.
- **The Lakeside Laboratory dive (#43).** The professor (`soh/src/overlays/actors/ovl_En_Mk/z_en_mk.c`,
  `EnMk_Update`) scores a dive by `yDistToWater` while Link is underwater (355 or deeper wins the heart piece), and
  voids the whole dive once Link wears the Iron Boots. A Zora sunk with B stands on OOT's iron boots
  (`Combo_FormBoots` in `z_player.c`), so his dive to the bottom was voided. The iron-boots rule now skips the Zora
  form, and his depth counts as a scale dive's. No fork had this fix. Logic already expected it: with "Logic counts
  form abilities" on, the Zora is credited with the Golden Scale, which is what `RC_LH_LAB_DIVE` asks for.

## Archipelago seed bridge: another player's item at a check (Ship2Ship 0.3.0, stage 3)

A Ship2Ship slot of an Archipelago generation is played from the seed the generation writes
(`AP_<seed>_P<n>_<name>.ship2ship.json`, also inside the slot data), as if Ship2Ship had generated it. No network is
involved yet; the client is stage 4. Everything is additive: a seed that is not an Archipelago seed loads and plays as it
did.

- **The seed** (`combo/rando/ComboApSeed.h`, pure header code, `combo/tests/ComboApSeedTest.cpp`). `finalize` with an
  `archipelago` object (`slotName`, `seedName`) writes `fileType` `Ship2ShipArchipelago` (`ComboSeedFileType.h`), which a
  build without this code refuses as "not a Ship2Ship seed". The seed's `archipelago` block holds `formatVersion` (1), the
  slot and room names and `otherPlayersItems`. `displaySeed` and `file_hash` are derived from the slot, the room and the
  master seed, so two slots of one room show different hashes. `finalize` fails when another player's item comes without
  the `archipelago` object.
- **The foreign kind** (`CrossForeign.h`). Each of `otherPlayersItems` gets a `foreign` entry flagged `ap`: `itemGame` is
  the check's own game, `itemName` the item's Archipelago name, `displayName` "<Player>'s <Item>" (the game tag dropped),
  `category` `major` for progression and `junk` otherwise. `ForeignItem` gains `ap` and `apPlayer`. The check holds the
  game's foreign sentinel at load time, as for a cross-game item, so every surface that names a foreign item (the
  pickup text, shops, hints, the trackers) shows `displayName` unchanged.
- **At pickup nothing is granted.** `OOT_DeliverForeign` and MM's `SendForeignCheck` show a toast and stop; the boss
  release and the Anchor catch-up skip the entry. The check is obtained like any other, so the obtained-check lists
  (`Combo_SOH_GetObtainedChecks`, `Combo_MM_GetObtainedChecks`) already say which locations to send
  (`ApSentLocations`); no sent list is saved.
- **The look.** The Archipelago item model, in both games (see the next section). The container category, which
  Container Matches Contents and the skip-animation setting read, is `major` for progression, `lesser` for useful and
  `junk` for filler and trap.
- **Loading.** `Combo_ApplySeedJson` refuses an Archipelago seed that `ApSeedProblem` rejects (another format, no slot,
  an item at a check its game does not have, the foreign entries and the list disagreeing). The seed arrives like any
  other: dropped on the game window at the file select, found in the Randomizer folder, or chosen with the new "Load seed
  file..." button next to Generate (Combo > Randomizer; it hands the path to the file select as a drop does). The new file
  stores `combo.archipelago` (`slotName`, `seedName`, `receivedIndex` 0). The Plandomizer refuses an Archipelago seed.
- **The playthrough** (`ComboPlaythrough.h`) skips `ap` entries: the check holds native junk for the walk, as before.

## Archipelago item model and safe names (Ship2Ship 0.3.0)

Another player's item is drawn as the Archipelago logo instead of the sentinel's blue rupee, in both games, in three
looks: `gArchipelagoProgressiveDL` (the logo with a gold arrow) for progression, `gArchipelagoItemDL` for useful and
`gArchipelagoJunkDL` (the same geometry in greyed colours) for filler and traps.

- **The models** are by aMannus, from `jeromkiller/Shipwright_archipellago`, tag `Client_1.4.2` (`30fe440dd`), folder
  `soh/assets/custom/objects/object_archipelago_item/`, copied unchanged into ours (87 files: the three display lists,
  their `_vtx_`/`_tri_` parts and the materials; the Blender sources and the notification icons are not taken). They are
  display-list resources with no textures, so MM draws them through the existing `__OTR__@oot:` routing from
  `soh.o2r`, with no conversion and no copy in `mm/assets/custom` (a copy would be a path collision). They are used under
  Ship of Harkinian's `ASSETS-LICENSE.md` permission for Ship projects; see `CREDITS.md`.
- **The draw** is the client's `Randomizer_DrawArchipelagoItem` (`soh/soh/Enhancements/randomizer/draw.cpp:1396` at that
  tag), re-expressed as a SIMPLE recipe of the foreign draw code: the opaque setup, scale 0.035 (`kApModelScale`), one
  display list picked by `ApModelPath(look)`. `ComboFillApDrawInfo` (`ComboForeignDrawOOT.h`) and
  `ComboFillApDrawInfoOOT` (`ComboForeignDrawMM.h`) answer before the `itemGame` tests that used to refuse an `ap` entry,
  so every draw site that already draws foreign items (shop shelves, held-up item, chests, freestanding items, and
  MM's `Rando::DrawItem`) shows it. The client's code itself is not copied (it has no license).
- **The class.** The apworld sends the item's Archipelago classification as `other.class` (progression flag first, then
  useful, then trap, else filler); `finalize` passes it into `otherPlayersItems` and the foreign entry's `apClass`.
  `ApLookFromClass` maps it: progression, useful, or junk (filler and trap). A seed without a class (stage 3's) looks by
  `advancement`: progression, otherwise junk. `formatVersion` stays 1; nothing was released.
- **Safe names.** The games' message text reads `%` (colours), `^`, `&`, `@`, `#`, `$`, `|`, `[[`, `]]` and
  `{{`/`}}` as codes, and MM reads byte values from 0x80 up (0xBF ends the message). `SafeApText` turns the codes and
  control characters into spaces, any non-ASCII character into one `?`, collapses space runs and cuts at 64
  characters; an empty name becomes "Someone" or "an item". `ApShownName` uses it, and `Combo_ApplySeedJson` runs
  `ApSanitizeSeed` on every Archipelago seed it loads, so a hand-made file cannot put a code into `displayName`.

## Archipelago online client (Ship2Ship 0.3.0, stage 4)

The launcher connects to an Archipelago server for a file made from an Archipelago seed (`combo.archipelago` in its
container, stage 3). Anchor co-op is off in such a file: loading one switches it off, the launcher's Anchor connect
refuses, and Settings > Online > Anchor co-op says so.

- **Code.** `combo/net/ComboArchipelago.{h,cpp}` is the client: its own translation unit, the only one that includes
  apclientpp, wswrap, websocketpp, asio and valijson (WinSock2 first, `/bigobj`, no precompiled header;
  `combo/CMake/ComboArchipelago.cmake`, an OBJECT library the launcher and the test harness link). Two threads: the worker
  owns the connection and talks to the rest through an event queue and a command queue; the game thread calls `Tick` from
  the launcher's per-frame seam (`Combo_SharedTick`). The worker never calls the game.
- **The bookkeeping is pure** (`combo/net/ComboApSync.h`, `comboApSyncTest`): `SendLedger` (which obtained checks the server
  lacks), `ReceiveLedger` (which received items to give, by index against `receivedIndex`), the room check, the item to
  game and native name, the server address, the toast text.
- **What is sent.** Every 0.5 s while the games can take work, the obtained checks of both games
  (`Combo_SOH_GetObtainedChecks`, `Combo_MM_GetObtainedChecks`, mapped by `ApSentLocations`) minus what the server holds:
  the server's own checked list read on connect, plus what this connection sent. Nothing about "sent" is saved, so a
  restart, a reconnect or a server restart resends exactly what the server never got. A check that holds another player's
  item is obtained like any other. Obtained checks that are not Archipelago locations (pre-placed items) are counted and
  not sent.
- **What is received.** `items_handling` is 0b101: other worlds' items and the start inventory. The file's own items are
  granted by its own pickups (stage 3 leaves nothing to grant for another player's item), so 0b010 would grant them
  twice. The server sends one list per slot, start inventory first, and resends all of it on every connect, so the count
  of items given (`combo.archipelago.receivedIndex`) alone tells what is new. Items are given in order, 8 per frame at
  most, through `DeliverCrossItem` (which also reaches the dormant game), once the played game is in play and the other
  game's save of the slot is resident; an item that cannot be given stays next. The count is written in the same save
  batch as the grant. An item whose name is not a Ship2Ship item is skipped and logged, and counted given.
- **Rooms.** A file syncs only with the room whose seed name its record holds (checked from `RoomInfo`, before the slot is
  even asked for) and as the slot it was generated for. A mismatch, a refused slot or a password error stops the
  connection and says why; it is not retried.
- **The goal.** Evaluated every tick from the persisted completion (both final bosses, or the Triforce Piece count) and
  sent as `StatusUpdate` goal once per connection, so a goal reached while offline is reported on the next connect.
  `Combo_OnFinalBossDefeated` and `Combo_OnTriforceProgress` already persist that completion; the client does not need a
  second call from them.
- **Notifications.** Received: "<Item> from <Player>", at most 4 per batch and one summary line; none for start inventory.
  Sent: "Sent <Item> to <Player>" replaces stage 3's "Archipelago:" toast in `OOT_DeliverForeign` and
  `Rando::MiscBehavior::SendForeignCheck` (`ApSentToast`, `ComboApSeed.h`). Every name goes through `SafeApText`.
- **Menu.** Settings > Online > Archipelago (`combo/gui/ComboArchipelagoPanel.cpp`) reaches the launcher through
  `ComboApMenuApi.h`. The server and slot are saved in the file (`server`, `connectSlot`, `autoConnect`); the file
  reconnects when it loads. The password is typed each session and kept in memory only.
- **Transport.** `ws://` works. `wss://` is built only with `SHIP2SHIP_AP_TLS` (OpenSSL); without it a bare `host:port` is
  taken as `ws://` and `wss://` is refused with a message.
- **Libraries**, pinned to junkx420's commits: apclientpp 7f33a38 (MIT), wswrap d0505e0 (MIT), websocketpp bce2586
  (BSD-3-Clause), asio 1-30-2 (BSL-1.0), valijson 1.0.6 (BSD-2-Clause). The data package of each room is cached under
  `archipelago/` in Ship2Ship's data folder.
- **Tests.** `comboApSyncTest` (unit). `scripts/ap/client_e2e.py` drives the real client over a fake game
  (`comboApClientHarness`) against Archipelago's own `MultiServer.py` on 127.0.0.1: connect, send, receive in order, start
  inventory once, reconnect, restart, server restart, wrong room and slot, the goal, with a second websocket client
  recording what the server itself delivered.
- **Console.** Settings > Online > Archipelago has a console like Archipelago's own text client
  (`combo/gui/ComboArchipelagoConsole.cpp`; the text model is `combo/net/ComboApConsole.h` and `ComboApConsoleInput.h`,
  unit-tested by `comboApConsoleTest`). Every `PrintJSON` message (and the older `Print`) is rendered on the worker thread
  with the ids resolved through the data package, coloured as NetUtils.JSONtoTextParser colours them (own slot magenta,
  other players yellow, items by flags plum, slate blue, salmon, cyan, locations green, entrances blue, `color` parts), made
  safe (`SafeText`: controls, escape sequences, C1 and text-direction overrides) and handed to the game thread through the
  event queue. The scrollback keeps 2000 lines. The input line sends `!` commands and chat as a `Say`; `/` commands
  (`/help /connect /disconnect /received /missing /checked /items /locations /ready /clear`, after CommonClient.py) run on
  the game thread in `Tick`. While disconnected only the connection commands work. The "Pop out" button opens the same
  console as a window of its own; its state is the CVar `gCombo.Archipelago.ConsolePopOut` (not part of presets). The
  password is never stored.

## Archipelago typed options (Ship2Ship 0.3.1)

**Why:** Archipelago's own Options Creator cannot edit an `OptionDict`, so the apworld's `oot_settings` and
`mm_settings` blocks were out of reach there. Every randomizer setting is now a typed Archipelago option, generated from
the games' own option definitions so the two cannot drift. Mostly combo-owned (`combo/rando/ComboApOptionsSchema.h`,
`scripts/ap/update_options_schema.py`, `apworld/ship2ship/`). Vendored deviations, all new combo exports:

- **`soh` `OTRGlobals.cpp`** - `SOH_DumpRandoOptionSchema`: every OoT option's CVar, name key, value texts and default,
  the menu's option groups and the logic tricks, read from `Rando::Settings` without touching a CVar.
- **`mm` `BenPort.cpp`** - `MM_DumpRandoOptionSchema`, which returns `Rando::StaticData::DumpOptionSchema()`.
- **`mm` `Rando/StaticData/OptionSchema.cpp` and `.h`** (new) - what `Options.cpp` does not say about an MM option: its
  display name, menu section, kind (toggle, choice, range) and range. The value names of a choice are the rando menu's
  own tables in `Menu.cpp`. `comborando --ap-options-schema` fails when an option has no entry, so a new MM option
  cannot reach the apworld unnamed.

- **`mm/2s2h/Rando/StartingItems.cpp`, `mm/2s2h/Rando/StaticData/Items.cpp`, `mm/2s2h/Rando/StaticData/StaticData.h`** - the default kit
  (`StaticData::DefaultStartingItems`, was a literal in `GetStartingItemsFromConfig`) is named once, so the config reader
  and the schema dump share it. `OptionSchema.cpp` adds the starting-items list to the dump: the kit and every item the
  menu offers for the list, with how many of it the menu lets a player add.
- **Starting items (0.3.1).** Majora's Mask's starting list is a JSON array in the config (null emptied, absent the kit),
  not an option, so the apworld carries it as `mm_starting_items`, a counter ({item spoiler name: how many}, an
  `OptionCounter` with `valid_keys`, so the Options Creator draws it) whose default is the kit. The oracle is always sent
  the list as `gRando.StartingItems` (the one list `clean_game_settings` allows), in the menu's order, because
  `MM_RestoreRandoSettings` leaves the configuration's list alone when the request has none, and the bundled generator's
  cache folder keeps the list an earlier run wrote. A count above what the menu allows is refused. The YAML export
  writes it from the config (the same place the game reads): absent or the kit writes nothing, null or `[]` writes `{}`.

**On future merges:** a new MM option in `Options.cpp` needs a row in `OptionSchema.cpp`. A new OoT option needs nothing
but its English name in `soh/assets/custom/lang/en_US.json`. Either way, run `scripts/ap/update_options_schema.py
--write` and commit `apworld/ship2ship/data/options_schema.json`; CI fails on a stale file.

## Archipelago catch-up and YAML export (Ship2Ship 0.3.1)

**Catch-up with the server.** A save of an Archipelago slot that connects marks every check the server holds for the
slot that the save has not obtained, and gives the item the seed placed there when it is the slot's own. This is what
moving a slot to another machine needs (play on the PC, then connect the same slot from a fresh save on the Deck): the
server remembers the checks, the save does not. Another player's item at such a check is only marked; the server has
given it to them already.

- **Code.** The ledger and the toast text are pure (`combo/net/ComboApSync.h`: `CatchUpLedger`, `SplitLocationsByGame`,
  `CatchUpToasts`; `comboApSyncTest`). `ComboArchipelago.cpp` plans it every location poll from the same list of obtained
  checks the send uses, before the send, so a check opened just now is never mistaken for one to catch up on. Each game
  does its part in a new export, `SOH_ReleaseNamedChecks` and `MM_ReleaseNamedChecks` (the combo-owned
  `ComboReleaseChecks.cpp` of each game, next to the boss release): the check is collected the way a release does it,
  its world pickup spent and the item given, so the trackers and the hint tracker's found status follow.
  `LauncherApGame::CatchUp` (`ComboShip.cpp`) calls both inside one save batch and queues a Shared Items reconcile.
- **Exactly once.** The check's obtained flag in the save is the only record: a check that is obtained is never named
  again, so a reconnect, a restart or the other direction (the Deck back to the PC) gives nothing twice. A game that cannot
  take the list yet (the other game's save is not resident) leaves it planned, and it is offered again.
- **Toast.** "Caught up: N checks, M items from your other save".
- **Tests.** `comboApSyncTest` (the ledger) and `scripts/ap/client_e2e.py` "catch up": a fresh second save of the slot
  against Archipelago's own MultiServer, with a restart, a reconnect, the reverse direction and a game that cannot take it.

**Export to YAML.** Randomizer > Archipelago > Export to YAML writes `Ship2Ship-<name>.yaml` under `Archipelago/` in the
data folder: the typed-option player file of the apworld for the current menu settings. The slot name follows
Archipelago's rules (at most 16 characters, no `{`, `}` or `%`). Nothing about the options is written twice: the
exporter (`combo/rando/ComboApYamlExport.h`) reads `apworld/ship2ship/data/options_schema.json`, compiled in by
`combo/CMake/ComboApOptionsSchemaData.cmake`, and the cross-game CVars and tables the in-game generator reads. Choice names
are quoted, because YAML reads a bare `yes`, `no`, `on` or `off` as a boolean. Settings the schema lists as not typed (the
goal's, No Logic, lists) are not exported and are listed in the file and in the panel. `comborando --ap-export-yaml <out>
--config <ship2ship.json> --slot <name>` runs the same exporter on a config file. Vendored deviation: `soh`
`OTRGlobals.cpp` `SOH_TrickTagsOfCsv` (the trick CSV's tags, through the table the generator reads the CVar with, so the
older numbered spelling resolves too). Tests: `comboApYamlExportTest` and `scripts/ap/test_yaml_export.py`, which loads the
exporter's file with the apworld's own option classes and compares the `open` request with the CVars. What the Archipelago
world cannot hold stays out of the file: MM's `StartingItems` list (when the player has emptied it, Majora's Mask's
Ocarina of Time and Song of Time are shuffled in a normal seed and start in an Archipelago one), the excluded locations
and the goal's own settings.

**Master Quest in the bundled generator.** A headless run with neither `oot.o2r` nor `oot-mq.o2r` beside it (the
apworld's bundled `comborando` has none) now treats both quests as available (`OTRGlobals` headless constructor), so the
Master Quest settings apply as they do in the game with both archives. Before, they were disabled and every Archipelago
slot generated with vanilla dungeons. A folder holding exactly one archive is unchanged.

## A save caught in a cutscene (Ship2Ship, after 0.3.2)

Ship2Ship writes OoT's whole save whenever an item arrives from MM, from Archipelago or from a release
(`Combo_PersistOOT`, `soh/soh/OTRGlobals.cpp`), so such a write can copy `gSaveContext` in the middle of a cutscene that
moves from scene to scene. Vanilla never saves there: its saves hold a scene cutscene index (`cutsceneIndex` 0xFFF0 or
above, which makes `Play_Init` load one of the scene's cutscene layers) only on a new file, for the intro. OoT's ending is
the long case: items still arrive from the Archipelago server after the goal, while the Chamber of the
Sages and Zelda's farewell play. On 2026-12-06 such a save held the Cutscene Map's entrance (0xA0) and index 0xFFF8
(Zelda's farewell), with the scene of the last real save, the Ganon fight. `Sram_OpenSave` started the load at Ganon's
Tower, as for any save made in that fight, with the farewell's index: a cutscene layer the tower does not have, a black
room, and a void-out that loads the same scene with the same index again and again.

**Vendored deviation:** `soh/src/code/z_sram.c` (`Sram_OpenSave`, `#ifdef COMBO_BUILD`). A save that holds a scene
cutscene index loads at the save point vanilla picks for its saved scene (the dungeon or Ganon's Tower entrance, else
Link's house or the Temple of Time by age), with no cutscene. Remember Save Location does not keep its saved entrance,
which is the cutscene's. Two indices are left alone: a new file's intro (0xFFF1 at Link's house, or at no entrance yet with
the randomizer's shuffled spawns), and 0xFFFD, a triggered cutscene being started, which `Play_Init` clears itself. The
load writes one `[ComboShip] the save was written in a cutscene` line to the log. The rule is in
`combo/rando/ComboSaveCutscene.h` (C, header only); `comboSaveCutsceneTest` covers it.

Left as it is: with entrance shuffle and Remember Save Location both on, a caught save whose scene has no fixed save point
loads at the unshuffled Link's house or Temple of Time spawn (the randomizer's savewarp keeps the entrance
`Sram_OpenSave` chose). The save keeps the rest of the state it was written with, Link's age included: after OoT's
ending, child Link.

## An MM save caught in the moon crash (Ship2Ship, after 0.3.3)

Majora's Mask's save is written from the live state the same way (`SaveManager_SaveCurrentForCombo`, from an item
arriving from Archipelago, from OoT or from a release, and from a reset with Autosave on), but OoT's failure cannot
happen there: every entry into MM (`Setup_InitImpl`, `mm/src/code/title_setup.c`) replaces the saved entrance and clears
`cutsceneIndex`, and `nextCutsceneIndex`, `sceneLayer` and `respawnFlag` are never loaded from a save.

MM reads its save back once more, mid-session: the moon crash. `Interface_StartMoonCrash` (`z_parameter.c`) writes the
save the new cycle starts from (`BeforeMoonCrash`, `MoonCrashSave.cpp`: the end-of-cycle save, in every randomizer save
or with Save on Moon Crash; see below), then sets day 4, `eventDayCount` 4 and 6:00 + 10 for its own cutscene, and the
fire wall's `CS_MISC_RESET_SAVE_FROM_MOON_CRASH` reads that save back (`Sram_ResetSaveFromMoonCrash`). An item arriving
during the crash overwrote it with the live state, on day 4. Read back, the cycle went on to a fourth day:
`Sram_IncrementDay` stops at day 4 and the next crash needs day 3, so there was no dawn and no next crash, and the
fourth day was saved with the next write.

**Vendored deviation:** `mm/2s2h/Enhancements/Cycle/MoonCrashSave.cpp` (`SavesEndOfCycleOnMoonCrash`, `#ifdef
COMBO_BUILD`). Every moon crash in a randomizer save writes the end-of-cycle save, whatever the seed's logic and the
Save on Moon Crash setting (the owner, 2026-12-06: "make it like normal mm"). Link goes back to the dawn of the first
day, keeping what the Song of Time keeps (masks, songs, main items) and losing what it resets (rupees, ammo and the
like). 2S2H does this only in a glitchless seed, and otherwise reads back the save's last write, which in vanilla is the
cycle's start. In Ship2Ship the last write is wherever the cycle was when an item last arrived, so a crash in a No
Logic, Nearly No Logic or Vanilla logic seed went back to that moment, and to the next crash soon after if it was late
on the third day. A vanilla Majora's Mask or back-to-back save still follows Save on Moon Crash, as in 2S2H; its tooltip
says so in a Ship2Ship build. The rule is `ComboMmSave_EndOfCycleOnMoonCrash` in `combo/rando/ComboMoonCrashSave.h`.
By the code (not tried in game), the Fourth Day glitch through the telescope now starts from the end-of-cycle state in
every randomizer seed, as it already did in a glitchless one and with the setting on: the hook runs before the crash
sets day 4.

**Vendored deviation:** `mm/src/code/z_sram_NES.c` (`Sram_ResetSaveFromMoonCrash`, `#ifdef COMBO_BUILD`). A save the
crash reads back on day 4 starts the new cycle: day 0, `eventDayCount` 0, 5:59, the clock `Sram_SaveEndOfCycle` leaves,
with everything else it holds, the item included. Vanilla writes nothing between the crash's start and its read-back,
so its read-back never finds a save on the crash's day.

**Vendored deviation:** `mm/src/code/title_setup.c` (`Setup_InitImpl`, through `Combo_StartCycleIfLoadCaughtInMoonCrash`
in `z_sram_NES.c`). A save loaded on entering MM on day 4 at the crash cutscene's own entrance (`ENTRANCE(TERMINA_FIELD,
12)`) was left in the crash before the read-back (a reset with Autosave on, or an item and a quit). It starts the new
cycle the same way, and arrives where any entry does (South Clock Town; on a resume with Remember Save Location, the
spot that remembers), where the first dawn comes next. Day 4 anywhere else is the Fourth Day glitch, which a save keeps in
vanilla too, and loads as it is.

Both write one `[ComboShip] ... the MM save was written during the moon crash` line to the log. The rules are in
`combo/rando/ComboMoonCrashSave.h` (C, header only); `comboMoonCrashSaveTest` covers them.

Left as it is: a fourth day already saved after an earlier read-back loads on day 4, since nothing tells it from the
Fourth Day glitch, and so would a save left in the crash outside its first entrance, if the crash's cutscene leaves
Termina Field's entrance 12 before the fire wall (the scene data was not checked). The Song of Time ends such a day; by
the code, so should the Clock Tower rooftop's five-minute moon crash timer, which starts on any day (not tried in game).

## A vanilla MM save's moon crash goes back to the cycle's start (Ship2Ship, after 0.3.4)

**Why:** with Save on Moon Crash off, Majora's Mask's moon crash reads back the save's last write
(`Sram_ResetSaveFromMoonCrash`). MM itself writes that save only at a cycle's start, so the crash goes back to the dawn
the cycle began at and its progress is lost. Ship2Ship also writes the live save over it
(`SaveManager_SaveCurrentForCombo`): when it continues an owl statue save (`Combo_MMDropOwlSaveBlob`), on a reset with
Autosave on, and on a return through the portal (a back-to-back save once Majora is beaten). A vanilla Majora's Mask or
back-to-back save's crash then went back to that moment instead, and to the next crash soon after if it was late on the
third day. The owner (2026-12-07) chose normal MM, following the setting: off goes back to the cycle's start, losing its
progress; on keeps it (the end-of-cycle save), as before.

**Vendored deviation:** `mm/2s2h/SaveManager/SaveManager.cpp` (`#ifdef COMBO_BUILD`). A vanilla save's section holds a
cycle-start copy next to `newCycleSave`, in its shape: `comboCycleStartSave` (`{ "save": ... }`). Only a cycle start
writes it: a new file (`SaveManager_WriteNewSave`) and MM's own write of its save (the flash seam's new-cycle page: the
Song of Time, the moon crash with Save on Moon Crash on, the first arrival in Clock Town, the dawn after the ending). An
owl save and Ship2Ship's live write keep it as it is, as every writer reads the section before it writes it back (the
launcher's live-write view passes the key through). The migrations run on it as on `newCycleSave`. A randomizer save
keeps none: its crash always writes the end-of-cycle save first and reads back its last write, so an item that arrived
during the crash stays (see above).

**Vendored deviation:** `mm/src/code/z_sram_NES.c` (`Sram_ResetSaveFromMoonCrash` and
`Combo_StartCycleIfLoadCaughtInMoonCrash`, through `Combo_MMReadCycleStartSave` in `SaveManager.cpp`). The crash's
read-back of a vanilla save reads the copy, and so does a vanilla save loaded on entering MM while left in the crash.
With the setting on, the crash's own end-of-cycle save is the copy, so the setting keeps its effect. The copy is read
only when it counts as many cycle resets (`threeDayResetCount`, which `Sram_SaveEndOfCycle` raises) as the live save:
a save from before the copy existed, or one whose copy an older Ship2Ship's cycle start left behind, reads back its
last write, as 0.3.4 did, until its next cycle start writes a current copy. The day-4 rule above still runs after
either read. One line goes to the log: `[ComboShip] ...: the MM save goes back to the cycle's start`, or `no current MM
cycle-start copy` when it falls back.

The rules are `ComboMmSave_WriteUpdatesCycleStart` and `ComboMmSave_MoonCrashReadBack` in
`combo/rando/ComboMoonCrashSave.h`; `comboMoonCrashSaveTest` covers them, old saves included.

Left as it is:
- A vanilla save's section is about twice the size (a save's JSON is about 360 KB), so its reads and writes take
  longer. A randomizer save's are unchanged.
- MM's own write also covers two save prompts that write the main save mid-cycle: the pause menu's with Pause Menu Save
  off and the game over's. Neither looks reachable in play (the pause prompt opens only with Pause Menu Save on, which
  writes an owl save instead). Either would be a cycle start for the crash, as it is in Majora's Mask itself.
- The copy is the save only: the shared health and magic and the Bottle Shelf, which the container keeps beside it, do
  not go back to the cycle's start (by the code; not tried in game).
- `threeDayResetCount` stops at 999, so after that many cycles a copy left behind by an older Ship2Ship would pass for
  the current one.
