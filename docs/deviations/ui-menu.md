# ComboShip deviations — Menu & UI

Preserved deviations — keep across upstream merges. See [../UPSTREAM_MERGES.md](../UPSTREAM_MERGES.md) for the merge mechanism.

## UIWidgets empty-combobox UB + combo-rendered MM rando menu (2026-06-09)

**soh side RETIRED 2026-09-28:** upstream now initializes `longest` in every soh overload; the MM
fix below stands.

**`mm/2s2h/BenGui/UIWidgets.hpp` (and `soh/soh/SohGui/UIWidgets.hpp`) — fix to a vendored upstream
bug:** every `UIWidgets::Combobox` template overload declared `const char* longest;` **uninitialized**,
then assigned it only inside the loop that scans the options for the widest entry. If the options
container is empty, `longest` stays garbage and the immediately-following
`CalcComboWidth(longest, ...)` → `ImGui::CalcTextSize` dereferences it → crash. Changed to
`const char* longest = "";` in all overloads, with a `// ComboShip:` comment explaining why. This is a
genuine upstream bug; OOT's `std::vector<std::string>` overload happened to already have the
initializer, but its three other overloads (map / `vector<const char*>` / fixed array) did not — those
were fixed too. WHY it surfaced: MM's rando "Seed" combobox reads `Rando::Spoiler::spoilerOptions`,
which is empty when the combo layer renders MM's always-available rando menu while MM is backgrounded.

**`mm/2s2h/BenPort.cpp` (`Combo_EnsureBenMenu()`):** belt-and-suspenders for the same symptom —
`spoilerOptions` is populated by `Rando::Init()` → `RefreshOptions()` at boot, but in the
combo/backgrounded render path that vector can be empty. `Combo_EnsureBenMenu()` (called by every MM
menu export — ExportMenu / InvokeCallback / EvalDisabled / DrawCustom) now calls
`Rando::Spoiler::RefreshOptions()` when `spoilerOptions.empty()`, so the menu has real options to draw.
`RefreshOptions` is idempotent (clears + repopulates) and only runs when empty. No new include needed
(`2s2h/Rando/Spoiler/Spoiler.h` was already included).

**Note:** other MM rando tabs (Logic / Items / etc.) may have their own backgrounded-live-state crashes;
out of scope here, handled as they surface.

## Menu code extraction to combo-owned headers (2026-06-10)

The ComboShip-written menu glue that lived inside the vendored trees was consolidated into
combo-owned, header-only units under `combo/menu/` (already on both games' include paths, so no
game CMake changes). The headers compile INTO each game DLL — only the SOURCE ownership moved —
so future upstream pulls conflict at most on small per-game glue blocks, never on the algorithms:

- **`combo/menu/ComboMenuExport.h`** — the two-pass count/reserve/fill CwMenu serializer that was
  copy-pasted in `soh/soh/SohGui/SohMenu.cpp` and `mm/2s2h/BenGui/BenMenu.cpp` (~260 lines each).
  Each game now keeps only its `WidgetTypeToCwKind` mapping + a Policy struct
  (`SohExportPolicy` / `BenExportPolicy`) + a one-line delegate. Pointer-stability invariant
  (reserve == fill) is now assert-checked and unit-tested
  (`libultraship/tests/combo_menu_export_tests.cpp`, mock-based, runs in `lus_tests`).
- **`combo/menu/ComboMenuDrawContent.h`** — the shared `Menu::DrawContent` ImGui body (~230 lines
  each) that mirrored the upstream `DrawElement` layout inside comboui's window. Each game keeps a
  Hooks shim (`SohDrawHooks` / `BenDrawHooks`) + a ~30-line wrapper. Upstream `DrawElement` is
  untouched. WHY a TU-glue header (`#error` guard, no own ImGui include): it must resolve each
  game's OWN UIWidgets/draw functions and per-module compile context.
- **`combo/menu/ComboMenuSharedContext.h`** — `ComboMenuContext::UseSharedImGuiContext()`, replacing
  2 static + 3 inline duplicated copies in `soh/soh/OTRGlobals.cpp` / `mm/2s2h/BenPort.cpp`.

Intentional micro-deviations from the pre-extraction bodies (do not "fix" back): empty tooltips are
no longer copied into owned-string storage (output still `""`); MM's redundant
`GetVectorIndexOf(sidebarOrder, …)` fallback clause was dropped (subsumed by the `std::find` over
`visibleSidebars`); OOT's widget label width now uses the clamped column count like MM (visible
only below 800px window width).

Net effect: vendored menu diff vs upstream shrank from ~1,630 to ~907 added lines across soh/ + mm/.

## hook_handlers.h re-added (combo-owned) (2026-06-11)

**`soh/soh/Enhancements/randomizer/hook_handlers.h`** — upstream has NO such header at our vendor
tip (functions in hook_handlers.cpp are static/self-registered). ComboShip re-added it to expose
`OOT_LookupForeign` (the per-slot foreign-item map lookup) to `Messages/MerchantMessages.cpp` and
the check tracker for cross-game item display names. The file contains only `#ifdef COMBO_BUILD`
declarations and MUST be preserved on future upstream merges — an upstream pull that "removes the
deleted file" silently breaks the foreign shop/tracker name builds.

## Dual-game title screen logos (2026-06-12)

**`soh/src/overlays/actors/ovl_En_Mag/z_en_mag.c`:** the OOT title screen now shows BOTH games'
logos — OOT's shrunk and shifted left, MM's title logo (mask + Zelda logo + subtitle, ROM-extracted
textures resolved against MM's ResourceManager via the G_COMBO_RM_PUSH/POP interpreter bracket) on
the right. Both games' flame-effect mask grids (OOT 3x3 `gTitleEffectMask*`, MM 2x3
`gTitleScreenDisplayEffectMask*` + per-cell `gTitleScreenFlame0-3`) draw behind their logos, scaled
and repositioned with them; MM's oscillating effect colors are replicated in the combo header
(OOT's EnMag doesn't carry MM state). The early-out therefore sits BEFORE the original effect-grid
combiner setup, so the skipped vendored region spans from `gDPSetCycleType` through the MQ
subtitle. All draw code
is combo-owned (`combo/title/ComboTitleLogos.h`, included after the LOGO_* macros so it can reuse
them and the EnMag_Draw* helpers). The vendored logo block in `EnMag_DrawInner` is left BYTE-INTACT
for upstream merges; a `#ifdef COMBO_BUILD`-guarded early-out (`if (ComboTitle_DrawLogos(...))
goto ...;` + a guarded label after the block) skips it at runtime, so non-combo builds compile the
file unchanged. On future merges, keep the include + the goto wrapper and re-check
that the duplicated OOT-logo draw sequence in ComboTitleLogos.h still matches upstream's (combiner
setup, texture names, MQ subtitle branch).

**`soh/CMakeLists.txt`:** added `${CMAKE_SOURCE_DIR}/combo/title` to the include dirs (next to the
existing `combo/menu` entry).

## File-select seed-hash icons for combo seeds (issue #32, 2026-06-23)

**Why:** stock SoH draws five item icons on the file-select as a visual seed hash so players can
match seeds/spoiler logs. The combo build showed five Deku Nuts (or an identical set every seed):
the combo generator owns generation and never runs OOT's `Playthrough_Init`, which is where vanilla
calls `GenerateHash()` to fill `Rando::Context::hashIconIndexes` — so the array stayed all-zero.
Scope is OOT only: combo boots into OOT's file-select and enters MM via transition, so MM's
file-select is never shown (MM's `finalSeed = 0` gap in `MM_InitRandoSaveFile` is a known follow-up).

**Change (vendored `soh`, minimal):** new export `SOH_SetComboSeedHash(uint32_t)` in
`OTRGlobals.cpp` (just after `SOH_ApplyRandoPlacements`) calls `ctx->SetHash(...)` + `GenerateHash()`
— mirrors stock `playthrough.cpp:64-73`. Added `#include ".../3drando/spoiler_log.hpp"` for the
declaration. Persistence/render are stock-wired (`SaveManager` copies into `fileMetaInfo.seedHash`;
`z_file_choose.c` renders it).

**Change (combo-owned, `ComboShip.cpp`):** `RunComboFill` computes a settings-aware display hash
`ComboHash(inputSeed + sohDump + mmDump)` and passes it to the new export *after*
`SOH_ApplyRandoPlacements` (which `ItemReset`s). Folding both static dumps in makes the icons
identify seed **and** settings: each dump is built from its game's live CVars and carries only the
settings-scoped pool, so OOT *and* MM shuffle/starting-item settings both vary the icons. Accepted
limitation (symmetric): a logic-only setting that doesn't change the shuffled pool (e.g. tricks)
won't change the dump, so won't change the icons.

**On future merges:** if upstream restructures `GenerateHash`/`SetHash` or the file-select hash
render, re-point the new export; the combo-side hash derivation is independent.

## File-select quest menu locked to Randomizer (2026-06-27)

**Why:** the combo build drives a randomizer through OOT's normal save flow; showing the Normal /
Master Quest / Boss Rush quest options on file-select is confusing since they're never the intent.

**Change (vendored `soh`, one COMBO_BUILD-guarded block):** in
`soh/src/overlays/gamestates/ovl_file_choose/z_file_choose.c`, the `MIN_QUEST`/`MAX_QUEST` macros
(which seed `questType` at init and bound the L/R carousel wrap) are redefined to `QUEST_RANDOMIZER`
under `COMBO_BUILD`. The carousel therefore starts on Randomizer and every L/R wrap lands back on it,
so the other quests are unreachable — no draw/branch code was deleted (the non-combo build is
byte-intact via the `#else`).

**On future merges:** if upstream changes the quest enum or the carousel wrap logic, re-check that
the locked `MIN_QUEST == MAX_QUEST == QUEST_RANDOMIZER` still resolves to Randomizer on every L/R
path (incl. the Master-Quest-absent skip loop).

**Hide-quest options (2026-10-09):** soh's six File Select "Hide ..." checkboxes and their
`HideQuestPreFunc` are compiled out under `COMBO_BUILD` (`SohMenuEnhancements.cpp`); they could not
change anything with the lock above. `SohFileSelect_IsQuestHidden` (`FileSelectEnhancements.cpp`) hides
every quest but Randomizer, so `CountVisibleQuests() == 1`: the one-entry carousel is skipped (no dead
L/R arrows) and stale Hide CVars in an old config can no longer change the flow. B from name entry now
returns to the main menu, as single-quest soh does.

## Live-apply settings changed from the combo menu (2026-06-28)

**Why:** the games' native UIWidgets call `ShipInit::Init(cvar)` after a widget change to re-run the
enhancement registered for that CVar; comboui only set the CVar, so combo-menu changes didn't apply
until the next `ShipInit::InitAll` (game boot / new save). New exports `SOH_MenuApplyCVarChange` /
`MM_MenuApplyCVarChange` (OTRGlobals.cpp / BenPort.cpp) run `ShipInit::Init(cvar)`; the comboui menu
model + `ComboWidgetRender` call them after each change. Fixes #27. **On future merges:** if the
native UIWidgets stop using `ShipInit::Init`-on-change, revisit.

## Shared-settings consolidation + dev-tool window fixes (issue #22, 2026-06-28)

**Why:** three related issues in the shared menu/window subsystem. (a) #22 — MM ignored the Shared
tab's Graphics/Audio/Controls and the per-game tabs redundantly exposed them. (b) Opening MM's "Save
Editor" showed OOT's: the shared `Gui::AddGuiWindow` keys by display name and rejects duplicates, so
MM's identically-named dev windows were dropped (OOT boots first). (c) Dev-tool windows only offered a
"popout" button, never rendering inline.

**Vendored (additive, `COMBO_BUILD`-guarded):**
- `mm/2s2h/BenGui/BenGui.cpp` — the 9 MM dev/debug windows whose names collide with OOT's (Save Editor,
  Actor/Collision/Message Viewer, Audio Editor, Mod Menu, Hook Debugger, Input Viewer (+Settings)) now
  register with `COMBO_MM_TRACKER_SUFFIX` (`"##MM"`), same mechanism as the trackers — map-key/ID only,
  visible title unchanged, empty in standalone. (Cosmetic Editor / DL Viewer differ from OOT's strings
  already, so they don't collide; Time Splits now does collide, see the Time Splits section.)
- `mm/2s2h/BenGui/BenMenu.cpp` — matching `WindowName(...)` popout refs carry the same suffix
  (`COMBO_MM_WINDOW_SUFFIX`). New `#ifdef COMBO_BUILD` inline `WIDGET_CUSTOM` entries render each dev
  window's `DrawElement()` inline (skipped when popped out, so no double-draw); live-world viewers
  (Actor/Collision/Message/DL/Event Log) gate on `Combo_MmIsForeground()` so they don't read MM's
  dormant/swapped play state when the MM tab is opened while OOT is foreground.
- `soh/soh/SohGui/SohMenuDevTools.cpp` + `OTRGlobals.cpp` — the same inline `WIDGET_CUSTOM` treatment for
  OOT's dev tools, gating live viewers on `Combo_OotIsForeground()`. Both `Combo_*IsForeground` helpers
  resolve comboui's `ComboUI_GetForegroundGame` once.
- `mm/2s2h/BenPort.cpp` — exports `MM_ApplyAudioVolume(seqPlayer, vol)` (→ `AudioSeq_SetPortVolumeScale`,
  the apply path MM uses instead of ShipInit) and `MM_ReloadControls()` (reloads MM's ControlDeck ports
  from the shared `gSettings.Controllers.*` CVars); `Combo_MmIsForeground()` queries comboui's
  foreground game. All inside the existing `COMBO_BUILD` export block.

**Combo-owned:**
- `combo/gui/ComboAudioBridge.{h,cpp}` — one-way mirror of OOT's canonical `gSettings.Volume.*` (int
  0-100) into MM's `gSettings.Audio.*` (float 0-1). `MirrorIfVolumeCVar` fires from the
  `ComboWidgetRender` apply-step; `SyncAllToMM` runs on MM entry. Graphics needs no bridge (one shared
  window) and Controls' data is already shared CVars.
- `combo/gui/ComboForeground.h` + `ComboTrackerVisibility.cpp` — cache the foreground game from the
  existing `ComboUI_OnForegroundGame` callback; expose `ComboUI::GetForegroundGame()` (C++) and
  `ComboUI_GetForegroundGame()` (C ABI, for MM's gating). On MM entry the callback also runs
  `ComboAudio::SyncAllToMM()` + `MM_ReloadControls` so changes made while MM was dormant take effect.
- `combo/gui/ComboMenu.cpp` — the per-game tab sidebar filter now also hides MM's
  Graphics/Audio/Controls/General (they live only in Shared, on shared CVars). **On future merges:** if
  MM's audio CVar names/scale change, update `kMap` in `ComboAudioBridge.cpp` (note: the OOT `Volume.*`
  defaults — Master 40, rest 100 — are duplicated in `kMap`'s `defaultPct` and must match
  SohMenuSettings.cpp, else an untouched slider reads as 0 and silences MM).

## Combo-side Advanced Resolution editor (issue #26 #3, 2026-06-29)

**Why:** SoH's Advanced Resolution editor (`soh/soh/SohGui/ResolutionEditor.cpp`) is built from
machinery the flat C-ABI menu snapshot can't carry — dynamic `WIDGET_TEXT` names set per-frame by a
`PreFunc`, an aspect-ratio combobox bound to a C++ static via `ValuePointer` (no CVar), two
`WIDGET_CUSTOM` draw lambdas, and a per-page `UpdateResolutionVars` MenuUpdate func. In the overlay
those widgets render broken (empty `{} x {}` readouts, an empty-CVar combobox, placeholder customs,
dead aspect/enable controls). User chose a combo-side reimplementation (works regardless of which
game is foreground) over a game-side custom-draw dependency.

**Combo-owned (no vendored edits):**
- `combo/gui/ComboResolutionEditor.{h,cpp}` — `TryRenderResolutionWidget(w)`, called at the top of
  `ComboWidgetRender::RenderWidget`. Intercepts the resolution widgets **by name/cvar** and renders
  combo controls over the effective `gSettings.AdvancedResolution.*` CVars (libultraship's shared
  `Fast3dGui::ApplyResolutionChanges` reads them live each frame). Stateless per-frame: the CVars are
  the source of truth. Live dims read from `Fast::Interpreter` via `Fast3dWindow::GetInterpreterWeak`.
  Owns the Enable checkbox + calls `SaveConsoleVariablesNextFrame` after writes so changes persist.
  Scope = core controls; niche extras (horizontal-res-field alt, NeverExceedBounds/ExceedBoundsBy,
  IgnoreAspectCorrection) intentionally omitted.

**On future merges (coupling — re-verify):** this **shadows specific SoH widget names** —
`"Aspect Ratio"` (empty-cvar combo), `"AspectRatioCustom"`, `"MoreResolutionSettings"`, the
`"Viewport dimensions"`/`"Internal resolution"` readout prefixes, the `"...is overriding these
settings"` / `"Click to disable N64 mode"` advisories — and **transcribes SoH's preset tables**
(aspect labels + X/Y, pixel-count labels + values, clamps). If SoH renames those widgets or changes
the tables, re-sync `ComboResolutionEditor.cpp` (else the widgets silently fall back to the broken
generic render). CVar prefix `gSettings.AdvancedResolution` comes from `CMake/lus-cvars.cmake`.

## Inline controller bindings on Shared → Controls (issue #26 #1, 2026-06-29)

**Why:** SoH's Controls page is popout-only (no inline bindings widget), so the combo overlay showed
just a "Popout Bindings Window" button — the user had to detach a floating window to rebind.

**Vendored (additive, `COMBO_BUILD`-guarded):**
- `soh/soh/SohGui/SohMenuSettings.cpp` — a new "Controller Bindings Inline" `WIDGET_CUSTOM` in the
  Controls section draws the "Configure Controller" (`SohInputEditorWindow`) inline, reusing the
  issue #22 inline-window mechanism (get the registered `GuiWindow`; skip when `IsVisible()`/popped
  out to avoid double-draw; `Update()` then `DrawElement()`). No foreground gate — the input editor
  only touches the shared `ControlDeck`, not OOT play state.

One inline editor (OOT's) covers both games: controls are shared `gSettings.Controllers.*` CVars and
`MM_ReloadControls` reloads MM from them, and MM's Controls sidebar is hidden in the overlay (above),
so no MM-side change is needed. **On future merges:** if SoH renames the "Configure Controller"
window, update the name string here.

## Link's Voice Pitch Multiplier CVar collision (2026-08-04)

**Why:** SoH stores its pitch slider as a float **leaf** `gAudioEditor.LinkVoiceFreqMultiplier`
while 2Ship stores **children** of that exact path (`.Enable`/`.Scale`). Upstream never meet; in the
shared ComboShip CVar table + single config both coexist, and `Config::Save`'s `unflatten()` throws
(json can't make one key both scalar and object) — an uncaught crash that also truncated the config
file (the `ofstream` opened before `unflatten`).

**Vendored (`COMBO_BUILD`-guarded):**
- `soh/soh/cvar_prefixes.h` — `CVAR_LINK_VOICE_FREQ_MULTIPLIER` resolves to the `.Scale` child in
  combo builds (upstream leaf otherwise); used at the 3 SoH sites (widget, reset button, z_actor.c
  read). Side effect: both games share one pitch value; MM still gates behind `.Enable`.
- `soh/soh/OTRGlobals.cpp` (`Combo_FinishInit`, after `RunVersionUpdates()`) — one-shot migration of
  the old leaf to `.Scale` (covers old combo configs, the legacy `gLinkVoiceFreqMultiplier` updater
  target, and launcher-imported standalone SoH configs, which all still produce the leaf). Gated on
  table presence (not float type — a legacy int leaf must still be cleared) and followed by
  `CVarSave()` so a mid-session `ConsoleVariable::Load` can't resurrect the leaf from disk.
- `libultraship/src/ship/config/Config.{h,cpp}` — all four `unflatten()` sites (`Save`, `Nested`,
  `SetBlock`, `EraseBlock`) route through a `TryUnflatten` helper that logs instead of throwing
  (the exception would unwind across the game-DLL boundary); `Save()` unflattens **before**
  opening/truncating the file; `Nested()` falls back to the last-good nested state on failure.
  Since 2026-09-28 `Save()` sits on upstream's atomic temp-file write (#1183); only the guard is ours.

**On future merges:** if upstream SoH renames the CVar or grows its own `.Enable`, drop the macro
seam and re-check the migration. Audited 2026-08-04: this was the only cross-game leaf-vs-subtree
CVar pair (other candidates were Color-CVar bases, never stored as leaves).

Follow-up (same day): the checkbox still didn't enable the slider — MM's `disabledMap` per-frame
refresh lives only in `Menu::DrawElement`, which never runs under comboui, so popout windows
(Audio Editor, Mod Menu) that draw via `MenuDrawItem` read a frozen disable flag.
`mm/2s2h/BenGui/Menu.cpp` (`Menu::MenuDrawItem`, `COMBO_BUILD`-guarded) now refreshes the map once
per ImGui frame. SoH needs no parity fix: its popout-drawn widgets have no disable-map preFuncs.

## Config::SetBlock drops writes when intermediate keys are missing (2026-08-10)

**Why:** `SetBlock`'s dot-walk only descended into keys that already existed — a missing
intermediate (e.g. `CVars.gRando` on a config that never saved a gRando key) made the whole write a
silent no-op. Surfaced as `MM_RestoreRandoSettings` failing to restore an empty
`gRando.StartingItems: []` kit: `SetStartingItemsInConfig` never landed, exact-seed repro fell back
to the default kit. (Related pre-existing quirk, handled by callers: nlohmann `flatten()` turns an
empty array into null; `GetStartingItemsFromConfig` treats null as empty.)

**Vendored:** `libultraship/src/ship/config/Config.cpp` (`SetBlock`) — create missing intermediate
objects and descend; a non-object in the path keeps the old silent no-op (`ComboShip:` comment at
site). Also (0.3.1) `TryUnflatten`: an empty config unflattened to null, so a headless run with no config file (the
Archipelago apworld's bundled generator) took no block at all, `SetStartingItemsInConfig` among them, and every seed kept
the default starting items. It is an empty object now.

## Mod ordering never survived a restart (2026-08-24)

**Why:** two independent defects, both combo-only.

(a) Both mod menus stored the user's mod order in the SAME CVar, `gSettings.EnabledMods` — soh via
`CVAR_SETTING("EnabledMods")`, MM via a hardcoded literal, and `CVAR_PREFIX_SETTING` is `gSettings`
in both games. In combo MM reuses OOT's Context and skips `InitConsoleVariables()`, so
ConsoleVariables is shared. `UpdateModFiles(init=true)` erases every listed name it can't find in
*its own* mods dir and rewrites the key; OOT scans `./mods/soh`, MM scans `./mods/2ship`, so each
wiped the other's names. OOT boots first and MM writes last, so after every launch the key held only
MM's mods (or `""`, since `./mods/2ship` is auto-created even when empty) and the order was rebuilt
path-sorted on the next boot. Same shared key also crashed OOT's Mod Menu: Edit -> Cancel re-reads
the CVar without pruning (`init == false`), then `DrawMods` hit `filePaths.at()` on an MM name.

(b) MM's `BenModalWindow` registered as `"Modal Window"`, which OOT already owns, so
`Gui::AddGuiWindow` rejected it and it was never drawn. MM's Mod Menu "Clear List" and "Apply &
Close" queue into a `BenModals` global vector that only that window drains — both buttons did nothing
at all, so an MM order could never be saved.

**Vendored (additive, `COMBO_BUILD`-guarded unless noted):**
- `mm/2s2h/Enhancements/ModMenu/ModMenu.cpp` — MM's key becomes `gSettings.EnabledModsMM`. A SIBLING
  leaf, never a child: `gSettings.EnabledMods.MM` would put a leaf and a subtree at one path, the
  failure behind `CVAR_LINK_VOICE_FREQ_MULTIPLIER`. Since `Config::TryUnflatten` now logs instead of
  throwing, that would silently drop every config write rather than crash.
- `mm/2s2h/BenGui/BenGui.cpp` — `"Modal Window" COMBO_MM_TRACKER_SUFFIX`. Nothing resolves MM's modal
  by name (MM uses the `BenGui::mModalWindow` static), and the visibility CVars already differed
  (`gWindows.ModalWindow` vs OOT's `gOpenWindows.ModalWindow`).
- `mm/2s2h/BenGui/Menu.cpp` — seed `menuThemeIndex` in the ctor (mirroring
  `soh/soh/SohGui/Menu.cpp`) **and** clamp it in `GetMenuThemeColor()`. Required: registering the
  modal makes it draw every frame from the Gui loop, and `THEME_COLOR` resolves to a member that only
  `UpdateElement()` sets — which under comboui runs only once MM's tab is drawn — so `ColorValues.at()`
  would throw out of 2ship.dll across the DLL boundary. The ctor seed alone is not enough:
  `MM_MenuDrawCustom` calls `Update()`, which re-reads the CVar unclamped, so the clamp belongs at the
  `GetMenuThemeColor()` funnel where every `THEME_COLOR` read passes. Also fixes a live crash for
  anyone with `gWindows.InputViewerSettings=1` (`InputViewerSettingsWindow::DrawElement` uses
  `THEME_COLOR`; `InputViewer::DrawElement` does not).
- `mm/2s2h/BenGui/BenModals.cpp` — `ImGuiPopupFlags_NoOpenOverExistingPopup` plus a `PushID("MM")`
  scope. Neither modal window calls `Begin()`, so both open at popup level 0 and hash their popup ids
  against the same window. Both games use the exact titles "Clear List" and "Apply & Close", so
  without the `PushID` MM would draw its message and buttons into OOT's popup with colliding button
  ids — one click could run the other game's callback. The flag is the level tie-break: it is
  one-way (OOT's `OpenPopup` stays unflagged), so OOT wins and MM retries next frame.
- `soh/soh/Enhancements/mod_menu.cpp` + `mm/.../ModMenu.cpp` — a plain "Apply" that writes the CVar
  and leaves edit mode without closing. `SetEnabledModsCVarValue` already calls
  `SaveConsoleVariablesNextFrame()`, so no explicit `Save()`; "Apply & Close" needs its own only
  because it closes before the next frame. Upstream's "Apply & Close" is unchanged, and in combo it
  takes both games down.
- Both mod menus, **not** guarded — a `filePaths.find()` skip at the top of `DrawMods`' loop. A
  genuine upstream bug (a file deleted mid-session throws out of the inline-menu draw path, and
  neither `SOH_MenuDrawCustom` nor `MM_MenuDrawCustom` has a try/catch); correct in standalone too,
  and an `#ifdef` around one `continue` would be worse than the line. The doc entry is the only
  record, since the line carries no `ComboShip:` marker — re-check it after upstream merges.

**Residuals, accepted:** OOT's Presets "Settings" block bulk-clears the whole `gSettings` subtree, so
an OOT settings-preset apply clears both mod lists — benign, they rebuild from disk. The
`GetMenuThemeColor()` clamp covers every `THEME_COLOR` read, but a dozen MM sites read
`gSettings.Menu.Theme` directly with `CVarGetInteger` and stay unclamped; soh's `Menu` is unclamped
throughout, unchanged here because OOT's modal was always registered. If a game's mods dir doesn't
exist, `UpdateModFiles` skips its whole body and leaves the list unpruned and unwritten. When a mod
file vanishes mid-session the skipped row leaves the up/down arrows working on raw vector indices, so
a swap with a skipped neighbour changes the list without changing what is drawn (and a shift-range
selection can pick up the invisible name) — cosmetic, in an already-degraded state.

**On future merges:** the theme seeding relies on soh's and MM's `UIWidgets::Colors` enums and
`ColorValues` maps being identical (`soh/soh/SohGui/UIWidgetOptions.hpp` vs
`mm/2s2h/BenGui/UIWidgets.hpp`) because `gSettings.Menu.Theme` is shared. If a merge diverges them,
the shared key becomes unsafe. Also re-check the `Modal Window` suffix and the "Apply" button if
upstream reworks the mod menu.

## Combo-owned overlay timers (issue #173, 2026-08-24)

**Why:** OOT's "Additional Timers" and MM's "Display Overlay" each showed only their own game's play
time, so a combo run never had a number covering the whole run. MM also had a live bug: its play time
is wall clock between flushes (`filePlaytime += now - lastTimeLog`) and `lastTimeLog` was never
advanced when combo swapped away, so hours spent in OOT were folded into MM's save at its next flush.

**Combo-owned:** `combo/gui/ComboTimersWindow.{h,cpp}` — window `Timers##Combo`, CVars `gCombo.Timers.*`,
settings under ComboShip Settings → Timers. The total is `OOT playTimer/2 + pauseTimer/3` (deciseconds)
plus MM's `filePlaytime/100`; both already live in the `.combosav`, and exactly one advances at a time.
Time of day / Navi / conditional draw only while OOT is foreground. `Combo_SetForegroundGame` pauses
and resumes MM's accumulator across every swap. The total tints green once both games are beaten
(`ComboUI_SetComboComplete`, pushed from the existing `combo.completion` flags — no new save key).

**No real-time (RTA) row, deliberately.** MM's `GetUnixTimestamp` (`mm/2s2h/BenPort.cpp`) assigns
`millis.count()` to a `long`, which is 32-bit on Windows, so every MM timestamp is truncated modulo
2^32 — `fileCreatedAt` lands around 8.6e8 where soh's untruncated ms is around 1.79e12. MM's own
timestamps stay self-consistent (differences survive the truncation until it wraps, every ~49.7 days),
so this is invisible inside 2Ship, but it makes MM and OOT timestamps incomparable. A first attempt at
an RTA row took `min(OOT firstInput, MM fileCreatedAt)` and displayed 496307 hours. **Never compare a
soh timestamp with an MM one** without fixing the truncation first.

**Vendored (all `COMBO_BUILD`-guarded):**
- `soh/soh/OTRGlobals.cpp` — `SOH_GetPlaytimeDeciseconds`, `SOH_GetOverlayTimers` (classification
  stays in soh so comboui hardcodes no vanilla enum values).
- `mm/2s2h/BenPort.cpp` — `MM_GetPlaytimeMs`, `MM_ComboPausePlaytime`,
  `MM_ComboResumePlaytime` + a running latch. The advance is implemented locally rather than calling
  `SavingEnhancements_AdvancePlaytime` so `SavingEnhancements.cpp` stays untouched. The
  `lastTimeLog != 0` guard matters because `z_sram_NES.c` zeroes it on a new file — treating 0 as a
  timestamp would add a whole Unix epoch (~57 years).
- `soh/soh/SohGui/SohMenuEnhancements.cpp` and `mm/2s2h/BenGui/BenMenu.cpp` — the native timer menu
  entries are `#ifndef COMBO_BUILD`. A sidebar allow-list is not enough: `ComboMenu::DrawSearchResults`
  walks both games' menu models unfiltered, so a search for "timer" would re-open the native window.

**Do not remove** the `TimeDisplayWindow` registration at `soh/soh/SohGui/SohGui.cpp:203` — its
`InitElement` is what loads the digit and icon textures the combo overlay draws with. Only its draw
is suppressed.

**Residuals:** the pause only flushes into memory — nothing persists MM's save on the way out — so
time played in MM without an owl/auto save is lost when the slot's MM blob is re-read (reset or
owl-save quit, `g_MmSaveInMemorySlot = -1`), and the total steps back to MM's last saved value. Same
as vanilla 2ship.

**Separate bug found while playtesting this, NOT fixed here:** MM's play time reads 0 after an owl
save because `SaveManager_LoadSaveFile` (`mm/2s2h/SaveManager/SaveManager.cpp`) reads only the
`newCycleSave` key and never `owlSave`. ComboShip's resume shortcut (`mm/src/code/title_setup.c`,
`COMBO_BUILD` block) goes through that function instead of vanilla's `Sram_OpenSave`, which picks the
owl page when `isOwlSave` is set and then deletes it on continue (`VB_DELETE_OWL_SAVE`). So an owl
save's whole state — not just play time — is discarded on a combo resume. Note that a new-cycle save
deliberately preserves `owlSave`, so a read-priority fix alone would let a stale owl save shadow a
newer cycle save; the delete-on-continue half is required too.

## Time Splits window + CVar clash (2026-09-28)

soh ported 2Ship's Time Splits, so both games registered the same window names and
`ImGui::Begin("Timesplits")`. MM itself registers both the leaf `gWindows.Timesplits` and
`gWindows.Timesplits.Settings` (leaf-vs-subtree: config stops saving); soh reusing that settings key
made the clash reachable from OOT's menu. soh's button CVar also never matched its own window's CVar
upstream, so the fix repairs that too.

Fix: soh's button uses `CVAR_WINDOW("TimeSplitSettings")` + an inline settings shim; MM's two windows
get `##MM`, its overlay ID `Timesplits##MM`, its settings CVar `gWindows.TimesplitsSettings` (old key
cleared on init), and `ComboTrackerVisibility` keeps only the foreground game's overlay in the Gui map
(same Remove/Re-add as notifications, see tracker.md).

## Merged pause menus: hexagonal prisms (2026-11-12)

Owner ask: "the entire Masks panel of the MM pause menu in the OOT pause panels, both item panels from both games in
each other's pause menus, every item equipable, and my dpad/cbutton equips line up in both games". Owner design
(same day): "make the pause cubes into hexagonal prisms with 6 tiles to scroll between". Owner hard rule: everything
from the other game looks and behaves 1:1 like its home game.

**Faces (R / stick right = +1; Z / L / stick left = -1; vanilla's page-turn animation, 60° per turn):**
- OOT: Hyrule items (OOT's item page) → Termina items (MM's item page) → Masks (MM's mask page) → Map → Quest →
  Equipment.
- MM: Termina items (MM's item page) → Hyrule items (OOT's item page) → Map → Quest → Masks → Hyrule equipment
  (OOT's equipment page).

**Geometry.** Vanilla's cube: pages 93.55 (OOT, `WREG(3)`) / 93 (MM) from the centre, camera on the opposite wall
(64 back), 157.55 / 157 from the page it shows. The prism keeps the page size: apothem = page width /
(2 tan 30°) = 187.2 / 1.1547 = 162.1, camera 4.55 (OOT) / 5.1 (MM) in front of the centre looking out, so the face
shown is exactly vanilla's distance (and size). Each face's transform is vanilla's per-page
Translate/Scale/flip/RotateY generalised to `face × 60°`. Every face is drawn every frame (MM now allocates all
four page vertex sets, `COMBO_PRISM_ALL_PAGES`), the active face last. MM's active 3D world-map plane keeps its
camera distance (208) the same way. Save / game-over prompt pages swing down in front of the active face.

**Page state.** The game page enums are untouched: the extra faces are `PAUSE_ITEM` pages with a combo "face" that
says whose page it is (`Combo_PauseFace` / `Combo_MmPauseFace`). `KaleidoScope_SwitchPage` starts a prism turn, the
turn's end (`func_808237B4` / `KaleidoScope_UpdateSwitchPage`) lands on the prism's face, the opening spin
(`func_808265BC` / `KaleidoScope_UpdateOpening`) reopens on the last face, and the camera
(`KaleidoScope_ComboSetPrismView`) replaces `KaleidoScope_SetView(eye)`. A side face is drawn with `pageIndex`
temporarily set to another page so it is drawn but not driven. The "To <page>" labels name the prism's neighbours.

**Foreign pages (1:1).** A foreign face is the owning game's page: its page tiles (MM: flat 180,180,120 prim colour;
OOT: per-column vertex gradients), icons, name plates and ammo digits, all from the owning game's ResourceManager
(`G_COMBO_RM_PUSH/POP`), and its cursor rules (MM: the cursor rests on any slot, white on empty; OOT: only on owned
items). Inventory is read live from the dormant save through `MM_ComboPause_*` / `SOH_ComboPause_*`
(`combo/menu/ComboPauseABI.h`). The Hyrule equipment face shows OOT's 4×4 equipment grid (upgrade column + three
pieces per row, equipped outline; no Link preview).

**Foreign items on buttons.** Encoded in the host's own button-item byte (no save-format change), naming the owning
game's inventory slot: OOT host 0x9E + MM slot, skipping 0xBF–0xC1 (→ 0x9E–0xD0); MM host 0xD0 + OOT slot
(→ 0xD0–0xE7), and with SoH's "Assignable Tunics and Boots" on, OOT's tunics and boots as the button slots OOT
stores for them (`SLOT_TUNIC_KOKIRI` 24 – `SLOT_BOOTS_HOVER` 29 → 0xE8–0xED). The host's slot byte for a foreign
button is the foreign id itself (unique, never a real slot), so both games' "same slot on another button → swap" rules work unchanged. A page's white "equipped" box goes only on a
slot of that page: a foreign button is boxed on its own game's face, and on the MM host also in MM's slot where a
back-to-back stand-in shows it (`Combo_MmPauseButtonShownSlot`, `KALEIDO_BTN_SHOWN_SLOT`, defined in `z_kaleido_scope.h` with `KALEIDO_SLOT_ON_MASK_PAGE` so the item and mask pages share one definition). Until 0.2.3, MM's Masks page
read a foreign id as a mask slot and drew its box at a stray spot, from vertex data past the end of `maskVtx` (#41,
inherited from WomboComboShip `35ae4d55`; the OOT host had the guard already). A shared item the host holds equips as the
host's own copy. HUD / equip-animation icons come from the owning game's RM. A foreign ammo item's button digits are
the owning game's count as a use spends it (MM host: `VB_DRAW_HUD_AMMO_COUNT` in `ComboPause.cpp`; OOT host: a fenced
`Interface_ComboDrawForeignAmmoCount` in `z_parameter.c`), green at the owning game's full bag, grey at 0; with shared
consumables on, that is the shared count (`ComboHealth::DormantAmmo`), and the foreign face shows the same number.
Use: OOT host — MM transformation
masks → the form system (any mask while transformed changes back), other MM masks → worn with MM's model
(`D_801C0B20`, routed `@mm:` DL on the head limb), MM's Deku Sticks, Deku Nuts, bombs, bombchus, bow, beans, ocarina,
lens and Hookshot (as the Longshot) → OOT's own code for the same item, on MM's bag for ammo, under OOT's age and button
rules (`Combo_PauseForeignHostItem`), the items in the "MM items in Hyrule" table below →
their ports, anything else → OOT's error sound. MM host — OOT's Keaton / Bunny / Truth / Goron / Zora masks → MM's own
masks, OOT's Deku Sticks, Deku Nuts, bombs, bombchus, bow and beans → MM's own code for the same item on OOT's bag
(`Combo_MmPauseForeignHostItem`), OOT's ocarina and lens → MM's own (`Combo_MmPauseUseItem`), the items in the "OOT items in Termina" table → their ports, anything else → MM's
error sound.

**Shared layout.** `ComboEquipShare` now carries each button's origin (`"cx"`, `"dx"`: owning game + slot); the
receiver puts its own item there when it has one, otherwise the other game's item as a foreign id, and empties a
button the sender had empty.

**Seams:** `soh/src/overlays/misc/ovl_kaleido_scope/{z_kaleido_scope_PAL.c,z_kaleido_item.c,z_kaleido_combo.c}`,
`soh/src/code/{z_parameter.c,z_player_lib.c}`, `soh/src/overlays/actors/ovl_player_actor/z_player.c`,
`mm/src/overlays/kaleido_scope/ovl_kaleido_scope/{z_kaleido_scope_NES.c,z_kaleido_item.c,z_kaleido_combo.c}`,
`mm/src/code/z_parameter.c`, `mm/src/overlays/actors/ovl_player_actor/z_player.c`; logic in
`soh/soh/Enhancements/randomizer/ComboPause.cpp` and `mm/2s2h/Rando/MiscBehavior/ComboPause.cpp`. Test harness:
`COMBO_DEBUG_PAUSE` / `COMBO_DEBUG_MM_PAUSE` (`combo/menu/ComboPauseHarness.h`).
## MM items in Hyrule (2026-11-13, branch feat/mm-items-in-hyrule)

Owner bar: "Every item has to work from both games in both games ... correct models, correct sounds, animations, all
of it, no sloppy analogs". Rule applied: each MM item used from OOT's pause (a foreign id on a C button / D-pad) runs
a PORT of MM's own code (MM's player item action, MM's actor, MM's models / animations / sounds through the "@mm:"
routing and MM's native sfx player); only damage and puzzle credit map to OOT (OOT damage flags, OOT bombable walls,
OOT's counterpart actors). Where Hyrule has nothing that reacts, the item still behaves as in MM (worn with MM's
model, MM's sounds) and the table says so.

Shared pieces added:
- `soh/soh/Enhancements/combo/ComboMmText.cpp`: MM's own messages in OOT's textbox. Reads MM's message table from
  MM's archive (`text/message_data_static/message_data_static`), translates MM control codes to OOT's (colours,
  newline, box breaks, quick text, two/three-choice, button glyphs; MM-only timers/delays/sfx dropped).
  `Combo_MmTextPrepare(mmTextId)` -> OOT text id `TEXT_COMBO_MM_TEXT` (0x9218).
- `Randomizer_DrawMmItemByName` (draw.cpp / combo/menu/ComboForeignDrawOOT.h): MM's GI model of an MM item by its MM
  rando name, for items Link holds up.
- `MM_ComboItems_SetSlot` (mm/2s2h/Rando/MiscBehavior/ComboHyruleItems.cpp): an MM bottle used in Hyrule writes its
  new content into MM's own slot (the button keeps its foreign id, which now names the new content).
- `Combo_MmPlayFanfare` / `Combo_MmStopFanfare` (ComboMmAudio.cpp, code_800EC960.c, audio_load.c): MM music sequences
  (Bremen March 0x53, Kamaro's Dance 0x71) played natively by OOT's engine on the fanfare player in MM script mode.

| item | works | what was ported | techniques verified | known gaps (reason) |
|---|---|---|---|---|
| Great Fairy's Sword | yes (child + adult) | MM EnMThunder GFS look (spin scale 4 / great 6, MM dust, MM charge aura), MM swing / spin sounds (MM sfx player), MM reach 5500 = OOT Biggoron row; 2S2H "Active item on B" (only for the GFS here; it replaced "Great Fairy Sword B-Button Attack" in the 0.2.0 update, and `Combo_FinishInit` migrates the old setting) and "Two-Handed Sword Spin Attack" CVars honoured (shared CVars); an item that leaves the sword out (a mask, the Lens, a nut, a spell, the ocarina, a bottle, a refused item) keeps it the GFS, and OOT's Biggoron's Sword on B swaps with it as a new held item (`gComboGfsInHand` changes only with the held item, z_player.c `Player_UseItem`) | draw + swing from C (child, adult), charged spin by holding C with TwoHandedSwordSpinAttack on (screenshots gfsA / gfsC) | damage credit = OOT Biggoron flags, except where an OOT enemy's table has no Giant's Knife reaction at all (Big Octo: DMG_ENTRY(0, 0) for every Giant slash, spin and jump): there it hits as the stronger of that enemy's Master and Kokiri rows (z_collision_check.c `Combo_TwoHanderTableEntry`; Big Octo: slash / spin 1, jump slash / great spin 4); MM's instant great spin (Swordsman's flag) is not read in Hyrule |
| Powder Keg | yes (Goron form) | MM EnBom keg branch (z_en_bom_combo_keg.c) + MM EnClearTag large explosion; MM keg ammo (its 0/1 on OOT's button since 2026-11-24, as MM's HUD shows it); Goron-only use and lift (MM rules); fuse 200; MM sounds; MM barrel / skull / fuse models | Goron takes the keg out overhead, sets it down, fuse burns, MM explosion with rays and smoke (keg-48..68, log "MM keg exploded") | breaks OOT bombable walls / boulders through OOT's explosive flag (radius 200, damage 4); fuse sound doesn't speed up (MM channel IO not in the native sfx player); a held keg isn't respawned across a scene change; non-Gorons get the error sound (button not greyed) |
| Pictograph Box | yes | MM picto lens, MM HUD focus frame, shutter, capture -> I8 -> I5 in MM's save, MM 0xF8 "Keep this picture? Yes/No" (MM's text), photo shown again on reuse, ColorPictograph CVar | lens, shutter, prompt, Yes, exit, reuse shows the photo (picto-48..88) | no Hyrule photo subjects (snap flags cleared); the prompt box is OOT's; MM's save isn't written to disk while in Hyrule (the colour PNG is) |
| MM bottles (potions, milk, fairy, fish, bug, Poe, blue fire) | yes | OOT's bottle actions (MM's are the same code) writing the MM bottle's own slot (MM_ComboItems_SetSlot, which also updates MM's own buttons on that slot); MM content colours; OOT's bottle button rules (`restrictions.bottles`, exempt from `restrictions.all`: soh z_parameter.c `COMBO_BOTTLE_LIKE`); since 2026-11-24 the change is written to MM's save before MM loads it again (`Combo_HyrulePersistDormantSave` in MM_RunGame / MM_ResumeGame / MM_LoadSaveForCombo; before, a drunk potion was back in Termina) | Chateau drunk: MM slot 18 0x25 -> 0x12 (log); persistence code only | MM bottles can't catch blue fire (MM's catch table has none); forms can't use MM bottles yet; an MM fairy doesn't revive Link in Hyrule; the change is lost if the game is closed in Hyrule before Termina is entered again |
| Chateau Romani | yes | MM drink (heal + magic) + infinite magic (MAGIC_STATE_CONSUME and lens drain skipped) | log "infinite magic until dawn" | adapted: lasts until the next OOT dawn (06:00) instead of MM's cycle reset; not saved |
| Deku Stick, Deku Nut (when OOT has none of its own) | yes (2026-11-24, untested) | OOT's stick and nut actions (MM's are the same code: take-out ammo check, break, burn-out, nut throw), checking and spending MM's bag (`Combo_PlayerAmmo` in z_player.c; with shared consumables on, the shared count via `Combo_SharedMmAmmoSpend`, otherwise MM's resident save, as for the Powder Keg); before this, the error sound | code only | OOT's stick model in hand; OOT's age rule for its own sticks (child; Timeless Equipment, Unified Inventory and Unrestricted Items lift it, `Combo_PauseForeignAgeOk`; until 2026-11-24 none); forms can't use them (OOT's rule for its own sticks and nuts); a stick keeps the bag it was taken out with |
| Hero's Bow and arrows (when OOT has none of its own) | yes (2026-11-24, code only) | OOT's bow action (MM's is the same code: the arrow count in `func_80834380`, the shot in `func_808350A4`), OOT's EnArrow with OOT's bow model, checking and spending MM's quiver (`Combo_PlayerAmmo`, as for the sticks; the bow keeps the bag it was taken out with) | code only | adult only (OOT's rule; Timeless Equipment, Unified Inventory and Unrestricted Items lift it, and a child then shoots OOT's seeds, as with OOT's own bow); forms can't use it; minigames (horseback archery, the gallery) spend their own count; MM's fire / ice / light arrows not ported (MM's magic arrows are separate items with MM's magic costs; OOT's arrow cycling needs OOT's own bow); OOT's arrow drops need OOT's own bow (inference, not checked in game) |
| Magic Beans (when OOT has none of its own) | yes (2026-11-24, code only) | OOT's bean action (MM's is the same code: the take-out ammo check in `Player_UseItem`, the planting spend in `Player_ActionHandler_13`), planting in OOT's soft soil (ObjBean answers OOT's bean exchange, which runs unchanged), checking and spending MM's bag (`Combo_PlayerAmmo`, chosen at each press) | code only | child only (OOT's rule; Timeless Equipment, Unified Inventory and Unrestricted Items lift it); forms can't use them; logic doesn't know MM's beans plant OOT's soil (out of logic, not a softlock) |
| Ocarina of Time (when OOT has no ocarina of its own) | yes (2026-11-24, code only) | OOT's Ocarina of Time action: OOT's model, OOT's songs (OOT's quest songs and, in rando, OOT's ocarina buttons); before this, the error sound | code only | OOT's button rule (`restrictions.ocarina` only, exempt from `restrictions.all`: `Combo_HostItemDisabled` in soh z_parameter.c); forms play it as they play OOT's own; OOT's forced ocarina pulls still pick by OOT's own inventory (`func_8084B498`) |
| Lens of Truth (when OOT has none of its own) | yes (2026-11-24, code only) | OOT's lens toggle and OOT's magic drain (the drain now counts an MM lens on a button as the lens) | code only | OOT's button rule (`restrictions.all`, usable in the Treasure Chest Shop); forms can't use it (OOT's form rule) |
| Hookshot (when OOT has no hookshot or longshot) | yes (2026-11-24, code only) | OOT's Longshot action: MM's Hookshot flies 26 frames at 20 units (mm z_arms_hook.c `ArmsHook_Wait`), which is OOT's Longshot, so it runs as the Longshot (OOT's chain and tip models, which OOT's Hookshot shares) | code only | adult only (OOT's rule; Timeless Equipment, Unified Inventory and Unrestricted Items lift it); OOT's button rules (`restrictions.hookshot` and `restrictions.all`; usable on the bottom in Iron Boots); the Zora may use it (owner ruling for OOT's own); gives Longshot reach in Hyrule, which logic doesn't credit (out of logic, not a softlock) |
| Bomb, Bombchu (when OOT has none of its own) | yes (2026-11-24, code only) | OOT's explosive take-out (MM's is the same code: `Player_InitExplosiveIA`, the ammo and 3-on-screen checks in `Player_UseItem`), OOT's EnBom / EnBomChu with OOT's models, fuse and blast, checking and spending MM's bag (`Combo_PlayerAmmo`, as for the sticks); before this, the error sound | code only | forms can't use them (OOT's rule; MM's too); bombchu bowling spends the alley's count, as for OOT's own |
| Kotake's red potion | yes | MM maps it to the Poe drink (random -1 / +3 hearts) | code | |
| Spring / Hot Spring Water | yes | MM pour (release action) spawning MM's ObjAqua (new actor); hot water melts OOT's Obj_Ice_Poly (MM's rule) | code | no frozen Goron / watered bean in Hyrule |
| Gold Dust, Mushroom, Seahorse, Zora Egg, Hylian Loach, Deku Princess, Big Poe | yes | MM show route: bottle held up, MM 0xFE "This item doesn't seem to work here..." | same path as the Moon's Tear | no takers in Hyrule |
| Moon's Tear, Title Deeds, Room Key, Letters, Pendant | yes | MM show route with MM's GI model held up, MM 0xFE text, NA_SE_PL_PUT_OUT_ITEM | Moon's Tear held up + textbox (bottle-80) | |
| Bunny Hood | yes | MM Player_Action_13 1.5x run; MM air steering (no clamp to the run limit) so jumps keep the speed | code | not measured headless |
| Blast Mask | yes | B through MM's item path (ITEM_F0): an OOT bomb at the head with its fuse at 0 and its blast sphere put on it at spawn (MM EnBom_Init; OOT's EnBom sets it only in its body draw, which a fuse-0 bomb never reaches), so it reveals grottos, cuts grass, breaks bomb walls and boulders and hits switches and enemies as an OOT bomb does; cooldown 310 frames or 2S2H's "Blast Mask Cooldown" (`gEnhancements.Masks.BlastMaskCooldown`, shared CVar store), ticked every frame and reset with each new Link (MM Player field); MM's "Explode" B label (MM's do_action_static texture), B greyed out during the cooldown (MM Interface_UpdateButtonsPart2); the press counts only on its own frame (MM func_8082FDC4 reads `press`): one no item update takes is dropped, so B does nothing while the shield is held up with Z-targeting (both games skip the item update then: the shield sets itemAction to -1, MM Player_UpdateItems / Player_SetModelsForHoldingShield) and B with R on the same frame still explodes; MM scorched-mask fade; MM's blast sphere (`EnBom_ComboBlastMaskSphere`, MM EnBom_Explode): radius 100 from its first frame, and it stops hitting Link (AT_TYPE_ENEMY) at timer 7, after two frames, so a raised shield (Z-target + R, also in the air) is hit with the body and OOT's guard bounce wins as MM's does (MM func_80834600); with ISG that bounce leaves Link in a grounded action in the air, which is MM's Blast Mask hover; OOT's standing guard reaction lowers the shield where MM's (Player_Action_19) keeps it up, so `EnBom_ComboBlastMaskShielded` keeps a blast the shield bounced off Link's body | explosion on B, a second B during the cooldown does nothing (blast-44..64); world hits, label and cooldown setting: code only (2026-11-24); shield bounce and hover: code only (2026-11-24); dropped press: code only (2026-11-24) | self-damage = the OOT bomb hitting Link (AT_TYPE_ALL) when his shield is down, as in MM; after a standing guard the blast's second frame is ignored rather than bounced a second time (MM bounces it, so MM's Link slides back a little further); B is the mask's only while B holds a sword or nothing (MM: sword, nothing or Deku Nuts), so the bow on Epona or a minigame item stays on B; the grey-out applies only with a sword on B (OOT's `buttonStatus[0]` stashes the B item otherwise); blast size and timing are MM's, its damage and look OOT's bomb's |
| Bremen Mask | yes | MM Player_Action_11 march (MM anims, stride bob) + MM's Bremen March fanfare natively; OOT dogs / chicks follow (MM En_Dg / En_Nwc); MM's "March" B label; the ocarina in hand (MM func_80839978's PLAYER_IA_OCARINA: OOT's Fairy Ocarina model when OOT's slot holds it, otherwise the Ocarina of Time; like MM, no ocarina needed), and the item buttons rest while Link marches (MM's rule, as the ocarina isn't the held item). In Termina an OOT item held when the march starts no longer covers MM's ocarina hand (`Combo_MmOotHeldDL`) | march + fanfare start, no crash (log); ocarina in hand: code only (2026-11-24) | chicks don't grow into cuccos; the dog doesn't wait for the beat; B is the mask's only while B holds a sword or nothing |
| Kamaro's Mask | yes | MM Player_Action_12 dance + MM Kamaro's Dance fanfare; MM's "Dance" B label | code (same path as Bremen) | no Rosa sisters in Hyrule; B is the mask's only while B holds a sword or nothing |
| Stone Mask | yes | MM's per-actor checks mirrored in the OOT counterparts: Keese, Guay, Bubbles, Mad Scrub, Dodongo, purple Gerudo guards, Leever, Like Like, Skulltula, Tektite, Beamos | code review | OOT-only enemies (Stalfos, Moblins, ...) ignore it, like MM's non-checking enemies |
| Captain's Hat | yes | MM En_Skb: Stalchildren stop attacking, turn friendly, MM idle / salute, MM lines 0x13F6-0x13F8 | code review | ReDeads: MM reacts only with its dancing types (none in Hyrule) |
| Garo's / Gibdo Mask | worn | MM reactions are Ikana-only (Garo encounters, dancing ReDeads, Gibdo NPCs) | | nothing in Hyrule reacts (MM rule) |
| Mask of Scents | yes | MM voice bank 7, MM sniffing idle (cl_msbowait), no fidgets | code | MM has no speed effect; no MM mushrooms in Hyrule |
| Mask of Truth | yes | Gossip Stones read as with Truth | code | MM dogs' thoughts: OOT dogs can't be picked up |
| Great Fairy's Mask | yes | MM hair sim incl. its stray-fairy reaction (strands float + sparkle); MM stray fairies at OOT checks are MM's EnElforg (drift, fly to Link's waist with the mask, chime, collect) — see "MM stray fairies in Hyrule" below | see below | see below |
| Couple's / Circus Leader's Mask | worn | MM animated material / tears + bubbles | code | NPC reactions are Termina-only |
| Giant's Mask | disabled | MM rule: only in Twinmold's arena; button disabled, error sound | | by design |
| All-Night, Postman's Hat, Kafei's, Romani's, Don Gero's, Keaton | worn | MM model + MM on/off sounds | | only Termina NPCs / objects react |
| MM swords / shields | n/a | no MM equipment face on OOT's pause | | skipped |

### MM stray fairies in Hyrule (2026-11-13, branch feat/stray-fairies-hyrule)

Owner: "randomizer can have great fairy pieces in oot levels so the mask should react to that." An MM stray fairy at an
OOT check (freestanding, or released from a pot / crate / beehive / grass / rock / tree / wonder spot) is MM's EnElforg,
ported line for line (`soh/src/code/z_en_item00_combo_strayfairy.c`): the check's EnItem00 (ITEM00_SOH_DUMMY whose item
is RG_COMBO_FOREIGN drawn by MM as gStrayFairySkel) adopts the fairy on its first update and swaps its update / draw /
destroy. MM's own skeleton, flying animation and per-area colour texanim (per-actor SkelAnime, head flipped by facing:
`ComboForeignAnim_InitInstance` / `_DrawInstance`), MM's drift around home (speed 1, deliberate orbit), MM's sparkles,
MM's collect ranges (xz < 30, y in (-68, 12)), +3 hearts, 80 frames circling Link with NA_SE_PL_CHIBI_FAIRY_HEAL. A
container release appears 40 units up with NA_SE_EV_BUTTERFRY_TO_FAIRY (MM Item_DropCollectible).
- Great Fairy's Mask worn (from OOT's pause, human Link): the fairy flies to Link's waist at speed 5 and chimes
  NA_SE_SY_FAIRY_MASK_SUCCESS once per fairy each time the mask goes on (MM sounds through the native MM sfx player).
- Hair: MM's ACTORCTX_FLAG_3 is `gComboStrayFairyNear`, raised by a free-floating fairy and by a pot / crate / beehive
  still holding one (MM's ObjTsubo / ObjKibako2 / ObjTaru / ObjComb do the same, culling off); the mask's hair sim
  (z_player_lib.c) floats the strands and sheds MM's Player_DrawStrayFairyParticles; cleared at the end of Player_Draw.
- The check: collection sets the pickup's own flag (randomizer inf / collectible), exactly what touching the EnItem00
  did, so OOT's queue presents and OOT_DeliverForeign grants the fairy into MM's save (MM's randomizer does the same:
  VB_GIVE_ITEM_FROM_ELFORG false, flag -> rando queue).
- Chests: MM's randomizer gives a chest's stray fairy through the get-item path (EnBox VB_GIVE_ITEM_FROM_CHEST), so OOT's
  chest give is kept, and chests do not raise the hair flag (MM's rando chests hold GI_RECOVERY_HEART). NPC rewards
  unchanged.
- Verified headless (file2 seed, Hyrule Field): drift (sfA), touch collect + delivery "OOT delivered foreign item
  'Stone Tower Stray Fairy' to MM (from check 'LH Grass 9')" (sfB), mask on -> FAIRY_MASK_SUCCESS, target speed 5,
  fairy flew 150 units to Link and was collected, hair floating (sfC). Harness:
  `COMBO_DEBUG_SPAWN_STRAYFAIRY=<check name, '+' = space | auto>[,freestanding][,dist=N][,delay=N]` (spawns the real
  check's pickup in front of Link), trace `COMBO_DEBUG_STRAYFAIRY`.
- Owed / not ported: OOT fairy-shuffle checks (EnElf healing fairies carrying a stray fairy) stay OOT fairies; MM's
  bubble / enemy-held / collider stray-fairy types have no OOT counterpart; MM's CosmeticEditor stray-fairy colours not
  read; container hair flag not verified in a run (code path only); sounds not checked by ear (headless); `auto` may pick
  a chest check whose randomizer inf does not queue it (use a name).


## OOT items in Termina (2026-11-13, branch `feat/oot-items-in-termina`, IN PROGRESS)

Owner bar: every OOT item works in Termina as a PORT of OOT's own code (player item action + OOT actor + OOT
models/animations/sounds); only damage / puzzle credit maps to MM.

**Design.** OOT items without a Termina twin get their own MM item actions (`PLAYER_IA_COMBO_OOT_*`, appended after
MM's so no MM range check sees them) and run OOT's item code ported into MM's player
(`mm/src/overlays/actors/ovl_player_actor/z_player_combo_oot.inc`, included at the end of z_player.c; each function
names its OOT original). OOT actors are combo files in MM's overlay dirs: OOT's EnBoom as MM EnBoom params
`COMBO_OOT_BOOMERANG` (`ovl_En_Boom/z_en_boom_combo_oot.c`), OOT's Magic_Dark/Fire/Wind as new actors
`ACTOR_COMBO_MAGIC_DARK/FIRE/WIND` (`ovl_Combo_Magic_*`). Models are OOT's (`__OTR__@oot:` routed DLs; hand models
swapped in `Combo_MmOotHeldDL`), animations come from OOT's archive (new `__OTR__@oot:` routing in MM's
`ResourceMgr_LoadAnimByName`), raw OOT resources via `Combo_MmOotRawResource`. OOT's save stays the owner of ammo
(`SOH_ComboAmmoBag`, soh `ComboSharedHealth.cpp`) and age rules (`SOH_ComboTermina_*`, soh `ComboTerminaItems.cpp`,
additive). An OOT ammo item's count in Termina (button digits, MM's Hyrule face, what a shot spends) is one number,
`Combo_MmOotAmmo`: with shared consumables on, the shared count as OOT will show it on arrival (the shot spends from
it); off, OOT's own save, which a shot changes in memory and `SOH_ResumeGame` writes before OOT loads it again.
A bag Ship of Harkinian's Infinite Upgrades keeps full in Hyrule (`RAND_INF_HAS_INFINITE_*` in OOT's save, read live
through `SOH_ComboInfiniteMask`) is infinite in Termina too: `Combo_MmOotAmmo` is the full bag, a use spends nothing,
and no count is drawn on the button or MM's Hyrule face (`Combo_MmOotAmmoDigits`), as in Hyrule.
OOT's age rule (`gItemAgeReqs`; Unified Inventory, SoH
Timeless Equipment, Unrestricted Items and Adult Masks lift it, and a back-to-back slot doesn't apply it in Termina:
docs/deviations/back2back.md) greys and blocks items like OOT's pause does. Logic:
`mm/2s2h/Rando/MiscBehavior/ComboOotItems.cpp`. Harness trace: `COMBO_DEBUG_OOTITEMS=1`.

**Sound.** Measured (sequence emulator over both archives, tool kept outside the repo): every sound these items use
is byte/note-identical in MM at the same id (boomerang throw/fly/catch, hammer swing/hit, slingshot shot/flick/
reflect, hookshot, Nayru's Love, FW vanish, spell voices) EXCEPT `NA_SE_PL_MAGIC_FIRE` 0x879 (MM's flamethrower
sample is a lower-rate copy, corr 0.79), `NA_SE_PL_MAGIC_WIND_NORMAL` 0x87A (MM envelope tail half volume),
`NA_SE_PL_MAGIC_WIND_WARP` 0x87B (MM layer turns vibrato off), `NA_SE_IT_SLING_DRAW` 0x1821 (same recording,
re-encoded 2-bit ADPCM), and for later items the four iron-boots sounds and the hookshot-hang voice. No full OOT audio
port is needed; those ids need a targeted carry of OOT's script + font entry + sample (OWED).

| item | works | ported | verified (headless) | known gaps / owed |
|---|---|---|---|---|
| Boomerang (child) | yes | OOT func_80835800 chain + OOT EnBoom (speed 12, homing, 20-frame return, wall bounce, EnItem00/Gold Skulltula fetch, catch r=40), OOT anims, OOT child hand + boomerang model, OOT aim camera (CAM_MODE_BOOMERANG); dmg 0x10 = MM Zora-boomerang bit | throw + catch x3 (log `boomerang thrown/caught`) | flight not yet captured on screenshot (camera angle); item fetch / stun not exercised |
| Megaton Hammer (adult) | yes | OOT melee path: forward/side choice, OOT hammer anims + hit windows, no combo/lunge, OOT wall hit (hit-stop, quake, rebound), frame-7 / jump-attack frame-2 shockwave; credit DMG_GORON_PUNCH+POUND, impact = Goron ground pound | 4 swings, OOT anims, shockwave each forward swing; OOT hammer model in adult hand (screenshots) | side swing / jump attack / switch+rock credit not exercised in harness |
| Slingshot (child) | yes (owner, Deck, 2026-11-24: seeds run out) | OOT bow/slingshot chain (unk_B28 2), OOT seed (MM kept ARROW_SEED), OOT bullet bag ammo, OOT sling draw/flick sfx, OOT child hand + rubber band + first-person arm; seed count on the C button / D-pad (`VB_DRAW_HUD_AMMO_COUNT`, MM's places and colours) and on MM's Hyrule face | — | the count on button and pause face is owed a Deck check (2026-11-24 fix: none was drawn, the face showed OOT's stale save); OOT's rando infinite bullet bag is honoured in Termina since 2026-11-25 (no count, no spend; Deck check owed); draw sfx re-encoded in MM |
| Din's Fire | builds, untested | OOT cast action (Player_Action_808507F4) + Magic_Fire port (OOT sphere/texture/tint/vertex alpha), credit DMG_FIRE_ARROW | — | test owed; 0x879 sample degraded in MM |
| Farore's Wind | builds, untested | Magic_Wind port (OOT curve skeleton), warp point set/return/dispel, point saved in MM save (`shipSaveInfo.comboFaroresWind`), OOT arrival | — | test owed; choice box is Termina's message box with OOT's 0x3B wording; 0x87A/0x87B differ |
| Nayru's Love | builds, untested | Magic_Dark port (orb, diamond, invincibility -100, 1200 frames, song kills it, carries across scenes via MM's nayrusLoveTimer remnant) | — | test owed |
| Hookshot / Longshot | builds, untested | no longer twins: OOT lengths (13 / 26 frames), OOT reticle reach, OOT tip + chain models | — | test owed; MM's own Hookshot stays on the Termina face |
| Skull / Spooky / Gerudo Mask | builds, untested | worn instantly (OOT), OOT model on head limb, one mask at a time | — | test owed |
| Deku Stick, Deku Nut (when MM has none of its own) | yes (2026-11-24, code only) | MM's own stick and nut actions (OOT's are the same code: take-out ammo check, break, burn-out, nut throw), checking and spending OOT's bag (`Combo_PlayerAmmo` in MM's z_player.c, `Combo_MmOotAmmo` / `Combo_MmOotChangeAmmo`: the shared count with shared consumables on, otherwise OOT's save); before this, the error sound | — | MM's stick model in hand; MM's form rule (sticks: human only; nuts: human and Deku), no OOT age gate (MM has none); a stick keeps the bag it was taken out with; Deku Link's B-button nut drop in flight stays MM's own bag |
| Bomb, Bombchu (when MM has none of its own) | yes (2026-11-24, code only) | MM's own explosive take-out (OOT's is the same code: `Player_InitExplosiveIA`, the ammo and on-screen-limit checks in `Player_UseItem`), MM's EnBom / EnBomChu with MM's models, fuse and blast, checking and spending OOT's bag (`Combo_PlayerAmmo`, as for the sticks) | — | human only (MM's form rule); a minigame's own bomb / bombchu count (MM `play->unk_1887E` / `unk_1887D`) is spent instead, as for MM's own |
| Hero's Bow and arrows (when MM has none of its own) | yes (2026-11-24, code only) | MM's own bow action (OOT's is the same code: the arrow count in `func_808305BC`, the shot in `func_80831194`), MM's EnArrow with MM's bow model, checking and spending OOT's quiver (`Combo_PlayerAmmo`, as for the sticks; the bow keeps the bag it was taken out with) | — | human only (MM's form rule), no OOT age gate (MM has none); minigames spend their own count; OOT's fire / ice / light arrows not ported |
| Fire, Ice and Light Arrows (when MM has none of its own) | yes (2026-11-25, code only; before this, the error sound) | MM's own bow with that arrow (`Combo_MmPauseForeignHostItem`: `ITEM_BOW_FIRE` / `_ICE` / `_LIGHT`), only with a bow Termina may use (MM's or OOT's; otherwise the Hyrule face refuses the button), MM's magic cost or a plain arrow without enough (`func_808306F8`), OOT's quiver while OOT has a bow there, else MM's (`Combo_MmPauseForeignAmmoItem`); the button shows OOT's bow-with-arrow icon | code only | forms can't use them (MM's form rule for its bow) |
| Magic Beans (when MM has none of its own) | yes (2026-11-24, code only) | MM's own bean action (OOT's is the same code: the take-out ammo check in `Player_UseItem`, the planting spend in `Player_ActionHandler_13`), planting in MM's soft soil, checking and spending OOT's bag (`Combo_PlayerAmmo`) | — | human only (MM's form rule), no OOT age gate (MM has none) |
| Ocarina (when MM has none of its own) | yes (2026-11-24, code only) | runs as MM's own Ocarina of Time (`Combo_MmPauseUseItem`: the press hands MM's code `ITEM_OCARINA_OF_TIME`), so MM's songs, form instruments and model | — | MM's button rule for its ocarina (a trade item: `restrictions.tradeItems`, exempt from `restrictions.all`) through `COMBO_BTN_RULE_ITEM` in mm z_parameter.c; MM checks that read MM's own inventory (first-cycle Termina Field, Tatl's hints, 2S2H's song items, pause owl warp) still need MM's ocarina |
| Lens of Truth (when MM has none of its own) | yes (2026-11-24, code only) | runs as MM's own Lens of Truth (`Combo_MmPauseUseItem`): MM's toggle and magic | — | MM's form rule (not Fierce Deity); MM's drain and first-person rule count an OOT lens on a button as the lens (`COMBO_BTN_RULE_ITEM`) |
| Roc's Feather (SoH rando item, in OOT's Nayru's Love slot) | yes (2026-11-24, code only; before this, the error sound) | SoH's `RocsFeather.cpp` on MM's player (`ComboOot_UseRocsFeather` in `z_player_combo_oot.inc`, the press in `Player_ProcessItemButtons`; same port as Varuuna/ComboShip PR #246 `CrossRocsFeather.cpp`): one jump per time in the air, back after 3 frames on the ground; SoH's jump animation from OOT's archive, SoH's heights (7.0 child, 7.5 adult) and forward push, ripple + splash, skip sound; OOT's fall start height is kept (MM's jump helper resets it). Any age (`SOH_ComboTermina_ItemAgeOk`: SoH sets the feather's age rule only in OOT's `Play_Init`); SoH's ENG name plate on MM's Hyrule face | — | human form only; SoH's child jump also plays player sound 0x20 from its zero voice id (OOT's `NA_SE_PL_LAND` slot), not reproduced; Nayru's Love ↔ feather cycling only in OOT's pause |
| Bottles | yes (2026-11-24, code only): twin rule kept (MM's own copy when MM holds the same content); otherwise OOT's bottle runs MM's own bottle code (OOT's is the same: drink, catch, fairy, release, hand over), its content in OOT's slot (`Combo_MmPauseForeignHostItem`, `Combo_MmPauseSetForeignBottle` in Player_UpdateBottleHeld, `SOH_ComboTermina_SetBottle`, written by `SOH_ResumeGame`); before this, the error sound | — | MM's form rule (every form), MM's bottle button rules (`COMBO_BTN_IS_BOTTLE` in mm z_parameter.c); catches only what OOT's save holds (no spring water, Zora Egg, Deku Princess, seahorse, mushroom); OOT's Blue Fire and Ruto's Letter don't run (MM runs blue fire as a bug); an OOT fairy doesn't revive Link in Termina; NPCs that fill an empty bottle fill only MM's |
| Ruto's Letter, OOT trade items | no (MM error sound) | — | — | OWED: hold up / show as OOT does |
| Hyrule Equipment face: tunics and boots | A puts them on (OOT's save); with SoH's "Assignable Tunics and Boots" a C button / D-pad direction takes them, and a press puts the piece on or back to Kokiri (SoH's `UseTunicBoots`) | `ComboPause.cpp` `UseGearOnPress`, `SOH_ComboTermina_ToggleEquipValue`; Goron Tunic heat and Zora Tunic water (`Interface_Update` hazard), Iron / Hover Boots (`Player_SetEquipmentData`) read OOT's save | — | Deck check owed (2026-11-24); human form only; MM's scene restrictions still grey the button (SoH keeps equipment enabled); no heavy-boots sound in MM |
| Hyrule Equipment face: swords, shields, strength, scale | no (MM's own in Termina); since 2026-11-25 the swords and shields are drawn greyed, as is a tunic or boots Link's age may not wear (`Combo_MmPauseEquipUsable`) | — | — | OOT shields on a button don't carry to Termina |

## SoH enhancements on OoT items in Termina (2026-11-25, branch `ultimate/xenh-termina`)

SoH's enhancements for an OoT item also apply when that item runs in Termina. The ports read SoH's own CVar strings (one CVar store for both games, SoH's defaults, read at use time; names in `ComboOotItems.h` as `COMBO_SOH_CVAR_*`), so each switch stays in SoH's menu. They apply only to OoT's own ports (`PLAYER_IA_COMBO_OOT_*`, OoT's EnBoom), never to MM's own items. No save or seed change.

- **Infinite Nayru's Love** (`gCheats.InfiniteNayru`, SoH `NayrusLove.cpp`): while the diamond is up, `ComboMagicDarkDiamondUpdate` holds `nayrusLoveTimer` at 0x44B, so it never flashes or ends. Unlike SoH, which sets the timer every frame whether or not the spell was cast, it only keeps a cast diamond (and its scene-to-scene re-cast) alive.
- **Fast Farore's Wind** (`gEnhancements.FastFarores`, SoH `z_player.c` `func_8083AF44` and `Player_Action_808507F4`): in `ComboOot_StartCast` / `ComboOot_Action_Spell` the cast animations run at 2 x 0.83, the hold before the ending animation is 10 frames, and the cast no longer waits for the magic meter to go idle. Not ported: the faster warp-point pointer (`Actor_DrawFaroresWindPointer`; Termina draws no pointer).
- **Hookshot reach multiplier** (`gCheats.HookshotReachMultiplier`, SoH `ovl_Arms_Hook/z_arms_hook.c` `ArmsHook_Wait` and `z_player_lib.c` reticle): OoT's Hookshot (13 frames) and Longshot (26) in Termina fly `length x multiplier` frames (`ArmsHook_Wait` in mm `z_arms_hook.c`) and the reticle reaches `38600 / 77600 x multiplier` (`z_player_lib.c`), through `Combo_MmOotHookshotReachMultiplier`, which is 1 for MM's own Hookshot (`Combo_HookshotIsMm` and `Combo_HookshotReachMultiplier` are declared in `z_arms_hook.h` for `z_player.c`). The extra reach is out of logic (not a softlock).
- **Boomerang reticle** (`gEnhancements.BoomerangReticle`, SoH `soh/Enhancements/Items/AdditionalReticles.cpp`): while Link aims OoT's Boomerang (`unk_ACC != 0`, SoH's `unk_834`), `Player_ComboDrawOotBoomerangReticle` (mm `z_player_lib.c`, called from the right-hand limb of `Player_PostLimbDrawGameplay`) turns the hand matrix by SoH's adult / child view angles and draws MM's hookshot reticle with SoH's unlimited range (`3.4e12`).
- **Hookshotable reticle and reticle colours** (`gEnhancements.HookshotableReticle`, `gCosmetics.HookshotReticle.Target.Value` / `.NonTarget.Value`, SoH `soh/Enhancements/Items/HookshotReticle.cpp`): for OoT's Hookshot and Longshot, `Player_DrawHookshotReticle` (mm `z_player_lib.c`) calls `Combo_MmOotDrawHookshotReticle` (`ComboOotItems.cpp`), which draws SoH's textured triangle (OoT's reticle texture and vertices through an `"oot"` resource bracket) in the target colour on a hookshot surface (`SurfaceType_IsHookshotSurface`), else the non-target colour; it declines (MM's reticle) when the setting is off and the non-target colour is the default. MM's own Hookshot keeps MM's reticle.
- **Fast Boomerang** (`gEnhancements.FastBoomerang`, SoH `z_player.c` `func_80835B60` and `ovl_En_Boom/z_en_boom.c`): pressing the item button while OoT's Boomerang is out calls it back and catches it at once (`ComboOot_Boomerang_Out` sets `EnBoom_ComboOotRequestQuickRecall`; `EnBoom_ComboOotFly` skips the return timer and the 40-unit catch radius). The Both games row links it to 2S2H's Instant Recall, but the per-game controls no longer mirror, and Instant Recall recalls on B, not the item button, so it is read directly. `boomerangQuickRecall` is a file static, as MM's Player has no such field; it is reset when a boomerang is thrown (SoH leaves a stale flag).
- **Hookshot Everything** (`gCheats.HookshotEverything`, SoH `Cheats/HookshotEverything.cpp`): OoT's Hookshot and Longshot in Termina stick to every surface (`ArmsHook_IsHookshotSurface` in mm `z_arms_hook.c`, `Combo_MmOotHookshotEverything`; the coloured reticle counts it too). MM's own Hookshot has MM's Hookshot Anywhere. Like the reach multiplier, it is out of logic.
- **Boomerang First Person** (`gEnhancements.BoomerangFirstPerson`, SoH `AlwaysOnFixes.cpp`; 2026-11-25, branch `ultimate/xenh-0.2`): with SoH's switch on, `func_8083868C` (mm `z_player.c`) aims OOT's Boomerang with `CAM_MODE_FIRSTPERSON` instead of `CAM_MODE_BOOMERANG`. MM's camera table runs both through `Camera_Subject1` with different parameters, so no camera code changes; where a camera setting has no first-person entry the mode change is refused and the camera stays as it was. SoH's exit from first person to follow the thrown boomerang has no counterpart: Termina has no follow camera for it. Not in-game tested.
- **Better Farore's Wind** (`gEnhancements.BetterFarore`): not ported, nothing in it applies in Termina. SoH uses it for three things: swapping the warp point with a per-age backup at the Master Sword (`z_demo.c`), lifting the ban in the Gerudo Training Ground and Ganon's Castle (`z_parameter.c`), and a debug-console command. Termina has no age, and no scene restriction on the spell. Its one warp point lives in MM's save (`shipSaveInfo.comboFaroresWind`) and the end of a three-day cycle does not clear it (`Sram_SaveEndOfCycle` does not touch `shipSaveInfo`), which is what the option gives Hyrule.
- **Slingshot reticle** (`gEnhancements.BowReticle`, SoH `AdditionalReticles.cpp`): while OoT's Slingshot is ready to fire (`func_800B7128`, with the seed actor in hand), `Player_ComboDrawOotSlingshotReticle` (mm `z_player_lib.c`) draws the hookshot reticle with unlimited range. MM's own bow has 2S2H's Bow Reticle, unchanged.
- **Bomb Timer Multiplier** (`gCheats.BombTimerMultiplier`, SoH `ovl_En_Bom/z_en_bom.c` `EnBom_Init`) and **which bombs count as OoT's**: a bomb or bombchu taken out on OoT's bag (`sComboBombBag` / `sComboBombchuBag` >= 0, set by `Combo_ChooseAmmoBag` when the item button is pressed) is spawned with `Combo_MmOotExplosiveOriginPending` set (`COMBO_EXPLOSIVE_SPAWN_BEGIN/END` in `Player_InitExplosiveIA`), and the actor's Init stores it (`EnBom.comboIsOotOrigin`; MM's own bombs never take the options). The OoT bomb's fuse is `70 x multiplier`; the bomb scales in and plays the take-out sound at once, and MM's cue at timer 67 is skipped (`comboFuseSetUp`), as SoH does. MM's bomb is one actor from fuse to blast (no separate explosion actor), so there is nothing else to carry the tag to. Not ported: SoH's spark threshold scaling (MM's bomb sparks on every frame).
- **Deku Nuts Explode Bombs** (`gEnhancements.NutsExplodeBombs`, SoH `z_en_bom.c` `EnBom_Init`): an OoT-origin bomb's body collider also takes `DMG_DEKU_NUT` (bit 0 in both games' damage flags), so a nut sets it off through MM's existing hit check (`AC_HIT` sets the timer to 0), as it does a bombchu. `EnBom_ComboInitOotOrigin`, mm `z_en_bom.c`.
- **Remove Explosive Limit** (`gEnhancements.RemoveExplosiveLimit`, SoH `z_player.c` ~4529): taking out a bomb or bombchu on OoT's bag is not refused at 3 active explosives (`COMBO_OOT_EXPLOSIVE_LIMIT_REMOVED` in mm `Player_UseItem`, inside MM's `VB_LIMIT_EXPLOSIVES` check). If 2S2H's own switch is on, its hook already lifts the limit for every explosive, so nothing is applied twice. The 5-explosive limit of Honey & Darling's minigame (an MM rule) is untouched.
- **Prevent Bombchus Forcing First-Person** (`gEnhancements.DisableFirstPersonChus`, SoH `z_player.c` ~14817): a bombchu taken out on OoT's bag (`EnBomChu.comboIsOotOrigin`, set in Init from `Combo_MmOotExplosiveOriginPending`) no longer puts Link in first person when released (`Player_Action_41`, `COMBO_OOT_CHU_SKIPS_FIRST_PERSON`). MM has no twin of this switch.
- **Remote Bombchu** (`gEnhancements.RemoteBombchu`, SoH `Items/RemoteBombchu.cpp`): with SoH's switch on, a bombchu taken out on OoT's bag is steered by 2S2H's remote-bombchu code (steer with the stick, B detonates, A lets go), even with 2S2H's own switch off (`CanSteer` in mm `Enhancements/Equipment/RemoteBombchu.cpp`; the hooks register for either CVar). With 2S2H's switch on, every bombchu is steered, as before, so nothing is applied twice. Deviation: SoH's own camera handling is not copied; 2S2H's focus on the chu is used.
- **Crouch Stab Hammer Fix** (`gEnhancements.CrouchStabHammerFix`, SoH `z_player.c` `func_808428D8`): OoT's Megaton Hammer's crouch stab always sets the swing's damage (`func_8083FD80`, `COMBO_OOT_HAMMER_CROUCH_STAB_FIXED`), even when 2S2H's Power Crouch Stab is set to one of its unpatched modes. With 2S2H's default (Patched) every weapon already does this. SoH's other fix, **Fix Hammer Hand** (`HammerHandFix.cpp`), is not ported: it patches the hammer-hand model in OoT's resource manager and only when Link is adult in OoT's save, so it needs an SoH-side export and a patch call at Termina scene load; the owner can decide if it is worth it.

## Dash After Roll in Hyrule (2026-11-25, branch `ultimate/dashroll`)

SoH gets 2S2H's "Dash After Roll" (Enhancements -> QoL -> Controls): keep holding A after a roll and Link keeps dashing. It uses 2S2H's CVar string `gEnhancements.Player.DashAfterRoll` with the same values (0 Off, 1 On, 2 Stack with Bunny Hood), so both games share one setting.

- Ported from `mm/2s2h/Enhancements/Player/DashAfterRoll.cpp` into `soh/soh/Enhancements/DashAfterRoll.cpp`: the latch is set while rolling with A held and not bonked (`av2.bonked`), kept for the one idle update after the roll, and cleared when A is released or the action leaves the plain run action (Z-targeting, anything else).
- The speed is applied in `SpeedModifiers.cpp` (`VB_PLAYER_MODIFY_RUN_SPEED`) through `Ship_GetDashAfterRollRunFactor`: 1.5x, but in "On" only when neither SoH's Bunny Hood effect nor the MM Bunny Hood already gives it. Jumps and dives out of a dash stay at the vanilla run limit, as with the "Faster Run" Bunny Hood.
- Forms: no check on the form, as in 2S2H (it tests the action, never the form). A form that rolls with OOT's roll (Zora, Fierce Deity, human) dashes; Goron and Deku have no OOT roll action, so the latch never starts for them.
- Not in-game tested (2026-11-25).

## 2S2H enhancements for MM forms and items in Hyrule (2026-11-25, branch `ultimate/xenh-hyrule`)

Forms and MM items in Hyrule are SoH reimplementations, so 2S2H's hooks (`COND_VB_SHOULD`) never fire there. Each enhancement is ported to the SoH side and reads 2S2H's own CVar string (one shared CVar store), with the same default; no new menu control, so the switch is the one in 2S2H's menu. No save or seed field changes. Forms get no logic credit, so none of this is in logic. Not in-game tested (2026-11-25, no build).

- **Goron: spikes need R** (`gEnhancements.Masks.GoronRollingSpikesRequireShield`): `Combo_GoronSpikesRetract` / `Combo_GoronSpikesCharge` in `z_player.c`; spikes charge only while R is held and retract when it is let go.
- **Goron: fast spikes** (`gEnhancements.Masks.GoronRollingFastSpikes`): +8 charge per frame at the charge step, as `GoronRollingFastSpikes.cpp`.
- **Goron: ignores magic** (`gEnhancements.Masks.GoronRollingIgnoresMagic`): no 2 magic up front, no drain, and no magic term in the charge and retract checks.
- **Zora: invert swim Y** (`gEnhancements.Player.InvertZoraSwimY`, default on): `Player_Action_ComboZoraSwim`'s stick Y is flipped when the option is off, as MM's `stickY *= -InvertControl`. The camera and aiming invert settings are not involved, as in MM.
- **Equip masks while swimming** (`gEnhancements.Masks.EquipWhileSwimming`): human Link's wearable MM masks keep their buttons off the bottom (`Combo_PauseMaskUsableWhileSwimming`, `Interface_UpdateButtons`). The Goron, Deku and Fierce Deity masks (and the Giant's) are not covered by MM's option and stay as before, so the Goron and Deku masks stay blocked in water (owner decision).
- **Underwater ocarina** (`gEnhancements.Player.UnderwaterOcarina`): on the bottom (iron boots, or the sunk Zora) MM's Ocarina of Time and a transformed Link's ocarina stay usable, on the button and in `Player_UseItem`. Human Link's own OOT ocarina keeps OOT's rule.
- **Infinite Deku hopping** (`gEnhancements.Player.InfiniteDekuHopping`): the last water hop still spins but refills the hops (not when dead), and the air steering after a water hop takes the full speed target (MM's `PLAYER_STATE3_200000`, `sComboDekuWaterHop`).
- **Fierce Deity putaway / always wield** (`gEnhancements.Player.FierceDeityPutaway`): nothing to port. Hyrule's Fierce Deity is OOT's Link with the Double Helix on B: A already puts the sword away and nothing draws it by itself, which is what MM's option gives. With the option off Hyrule's Fierce Deity still behaves as with it on.
- **3DS style mask equipping** (`gEnhancements.Masks.3DSMaskEquip`): a wearable MM mask used while transformed returns Link to human and goes on once he is (`sComboPendingMask`). The buttons were already enabled in forms in Hyrule; before, the mask only turned Link human.
- **Easy mask equip** (`gEnhancements.Masks.EasyMaskEquip`): on the Masks face of the pause prism, A on an MM mask picks it to go on or off with no button (second A cancels, the Giant's gives the error sound); it is used through `Player_UseItem` on the first update after the menu closes, and only when a button press could use it (`Combo_EasyEquipUsable`: not carrying, in a cutscene, talking, getting an item, dead, riding, on a ledge or ladder, in first person, crawling, grabbing a block, grabbed or playing the ocarina; the scene's trade-item restriction off; a form change only on the ground or in the water). If it can't, the error sound plays and the pick is dropped, never kept for later. The mask worn that way stays on with no button and has the white outline. Not ported: the "Decide" A-button label and MM's own outline art.
- **Persistent Bunny Hood** (`gEnhancements.Masks.PersistentBunnyHood.Enabled`): using the MM Bunny Hood, or A on it in the pause menu, flips a state instead of wearing it. It outlives buttons, forms and scenes, shows as a blue outline in the pause menu and keeps the 1.5x run in any form. The state lasts for the session only (MM keeps it in its save; Hyrule adds no save field): it counts only in a seed with both games, while the hood is in MM's mask page, and a load from the file-select screen resets it (and a mask picked but not yet used), so it never reaches another slot or a vanilla one. The hood is drawn on human Link's head only, not on the forms' heads.
- **Pictograph Box on C-Up** (`gEnhancements.Items.PictoBoxOnCUp`): C-Up opens the Box while MM's inventory holds it and no photo is kept; the error sound when the gate refuses. Hyrule's C-Up is Navi, so with a photo kept it stays Navi's.
- **Extra Powder Kegs** (`gEnhancements.Items.ExtraPowderKegs`): Hyrule's view of MM's keg bag holds three (green count at three). Hyrule has no keg shop or pickup, so that is all of the option there.
- **Bomb arrows** (`gEnhancements.Equipment.BombArrows`, 2026-11-25, branch `ultimate/xenh-0.2`, 0.2.x): OOT's bow fires bomb arrows from a button the pause menu flags, as 2S2H's `Equipment/BombArrows.cpp`. It counts only in a rando slot of a both-games seed (`Combo_BombArrowsEnabled`: the option on, `IS_RANDO`, not a one-game seed), so vanilla and single-game slots are untouched. A shot spends the arrow and the bomb of the bow's game: OOT's own bow, OOT's arrow and OOT's bomb (`Inventory_ChangeAmmo`); MM's bow on a button (a foreign id, run as OOT's bow, from MM's page of the pause menu when OOT holds no bow), MM's arrow and MM's bomb (`Combo_PauseForeignAmmoChange`, the shared count when sharing is on). The shared-consumables tick, if on, carries the counts to the other game. With an OOT bow, MM's bow on a button is OOT's own copy (the "shared item" rule), so only OOT's page cycles.
  - **Save:** `ship.bombArrowsEquipped` (`z64save.h`, saved by `SaveManager` as `bombArrowsEquipped`), one bit per `equips.cButtonSlots` index (C-Left, C-Down, C-Right, D-Up, D-Down, D-Left, D-Right). SoH's `LoadData` defaults a missing key, so older saves load with it off. A per-frame sweep (`ComboBombArrows.cpp`) drops the bit of a button that no longer holds a plain bow (OOT's, or MM's as a foreign id), so a layout from MM or a magic arrow clears it. **Age swap** (`Inventory_SwapAgeEquipment`, randomizer saves; one button layout for both ages): a button that keeps the bow keeps its bit. A button the bow gave way on (the age rule gives the new age's own item) parks its bit in `ship.bombArrowsParked` (saved as `bombArrowsParked`; a missing key loads as 0) and gets it back at the next swap if the bow is on that button again; a parked bit that finds no bow is dropped, and a choice made in the pause menu replaces a parked one (`Combo_BombArrowsAfterAgeSwap`).
  - **Pause menu** (`z_kaleido_item.c`): with the bow and the bombs owned and usable by this Link, A on the bomb slot flips it between the bombs and the bow with a bomb badge (the other face shows below it with the A prompt, through SoH's own cycle-extras draw; the inventory slot holds the bow only while the item page draws, `Combo_BombArrowsBeginSlotDraw`). A C button or D-pad press then equips OOT's plain bow with the button's flag (`Combo_BombArrowsPickEquip`); the flag follows the bow when the equip swap moves it. The equipped outline sits on the bomb slot while it shows bomb arrows, the equip animation and the count (the lower of arrows and bombs, green when the lower bag is full) wear the badge, and the name plate reads as the bow.
  - **MM's page** (`z_kaleido_combo.c`, the Termina face of OOT's pause cube): with MM's bow and bombs both held, OOT holding no bow and OOT's age rule letting this Link use the bow, A on MM's bomb slot flips it the same way (`Combo_BombArrowsMmCanCycle`, a separate session toggle). The slot then shows MM's bow icon with the badge, the name plate reads as the bow, the digits are the lower of MM's arrows and bombs, and a C button or D-pad press equips MM's bow as its foreign id with the flag (the outline sits on the bomb slot while it shows bomb arrows). The small preview of the other face with the A prompt, which OOT's page has, is not drawn here.
  - **HUD** (`z_parameter.c`): the button's bow wears a bomb badge, half its size (dimmed with no bombs of the bow's game), and its count is the lower of arrows and bombs (the arrow count with no bombs); MM's bow counts MM's.
  - **The shot** (`ovl_En_Arrow/z_en_arrow_combo_bomb.c`, tagged in `func_8083442C`, bomb spent in `func_808350A4`): a plain arrow nocked from a flagged button (not in the two archery minigames, not with no bombs) burns a 70-frame fuse with OOT's bomb model on its tip, flashing as `EnBom` does. It goes off, as an OOT bomb with its fuse at 0, on an enemy or wall hit once it has left Link's hand, or in his hand when the fuse runs out (spending the arrow he never shot, from the bow's game's bag: the arrow remembers its bow in `comboBombBowItem`). An arrow that flies out without a hit is gone with its bomb, as 2S2H's. The bomb on the tip is OOT's bomb model, not 2S2H's Get Item bomb, so its size (half a bomb) and the fuse sparks (at the arrow, not at the model's fuse) are by eye.
  - Not in-game tested (2026-11-25, no build).
- **Faster Hookshot** (`gEnhancements.Player.FasterHookshot`, 2026-11-25): MM's own Hookshot used in Hyrule (a foreign item that runs as OOT's Longshot) flies at twice the speed for half the frames and comes back twice as fast, as `FasterHookshot.cpp`: `ArmsHook_Wait` / `ArmsHook_Shoot` check `Combo_HookshotIsMm`, which `Player_UseItem` sets from whether the hookshot taken out is a foreign item. OOT's own Hookshot and Longshot are untouched. SoH's Hookshot Reach Multiplier cheat is for OOT's own Hookshot and Longshot only: `Combo_HookshotReachMultiplier` (`z_player.c`) is 1 while the hookshot in hand is MM's, in `ArmsHook_Wait` and the reticle (`z_player_lib.c`), so MM's Hookshot in Hyrule keeps its own reach and no longer stacks the cheat with Faster Hookshot (owner decision 2026-11-26, #20). Not in-game tested.

## Named presets and the ComboShip settings import (combo-owned)

**Why:** neither port has a settings preset that is safe here. OOT's preset apply replaces whole CVar blocks with
`Config::SetBlock`, and `gSettings` / `gEnhancements` are shared, so it wipes both games' mod lists and every key MM owns
(see the residuals under the mod menu above). Players also keep one install per play style only because of that.

**What:** Settings > Presets and Settings > Import from Ship2Ship or ComboShip in the combo menu (`combo/gui/ComboPresetsPanel.cpp`,
`ComboConfigImportPanel.cpp`).
- **Storage:** `presets/<name>.json` beside `ship2ship.json` (`ComboRando::DataDir()`: the working directory on
  Windows, `$SHIP_HOME` on Linux, the AppImage and macOS). Format `{"format":"Ship2ShipPreset","version":1,"settings":{"<dotted CVar>": value}}`;
  colours are 3 or 4 number arrays. Names are ASCII letters, digits, space and `- _ . ( )`, so the file name is the same on every OS.
- **Scope:** `combo/ComboPresetScope.h` is the one allowlist, used by save, apply, the menu import and the first-launch
  import. Roots found in the trees: soh `gRandoSettings gRandoEnhancements gCosmetics gEnhancements gSettings gTrackers
  gCheats gAudioEditor gAddTraps gGameplayStats gRemote gGeneral gOpenWindows gDeveloperTools`; 2S2H `gRando gCosmetic
  gEnhancements gSettings gModes gFixes gNotifications gHudEditor gDisplayOverlay gCheats gAudioEditor gRemote
  gDeveloperTools gWindows`. `gSettings` and `gRemote` are listed key group by key group; graphics, window, LED, debug,
  per-run state and the transient `Seeded` / `MmPlaced` markers are never carried. Mod lists
  (`gSettings.EnabledMods*`) and controls (`gSettings.Controllers.*`, mouse and nav keys) are import-only, behind
  "Also import mods list and controls".
- **Apply:** `ComboPresets::WriteLeaves` (`ComboPlayPreset.cpp`, the leaf writer that came with WomboComboShip's control
  presets, which are gone) writes only the preset's keys with the typed CVar setters, skips keys already at the
  requested value, hands each changed key to both games' `*_MenuApplyCVarChange` (a key one game does not know has no
  init func there, so the call is a no-op), reloads controllers when bindings changed, and saves. Never `SetBlock`.
- **Loaded save:** keys the randomizer reads at generation or slot bind (`gRandoSettings.`, `gRando.`, `gCombo.Rando.`) are
  held back unless the OoT file-select screen is up and MM is not foreground (`SeedBoundChangesAllowed`); the status
  line says how many were skipped. Everything else applies live.
- **Renamed settings:** the 0.2.0 merge renamed three CVars (`gRandoSettings.SleepingWaterfall` and
  `gEnhancements.TimeSavers.SleepingWaterfall` to `...SleeplessWaterfall`, `gEnhancements.Equipment.GreatFairySwordBButton`
  to `gEnhancements.Equipment.ActiveItemOnB`). A preset stores no per-key version, so `ComboPresets::Load` renames them
  from the `kRenamedKeys` table in `combo/gui/ComboPresets.cpp`; when a preset holds both the old and the new key, the
  new one wins. The preset format version is unchanged.
- **File check:** `ComboConfigTree::ReadConfigFile` is the one check for both imports. It returns a reason
  (`ComboConfigCheck` in `combo/ComboSettingsImport.h`): can't open, not JSON, no `CVars`, no `gCombo` (ComboShip files
  only), or this install's own `ship2ship.json`, which is never a source. Both screens show the reason in plain words
  (`ComboPresets::DescribeConfigCheck`), and a file that fails is not imported.
- **Menu import:** checks the file as above, copies the current config to `ship2ship.json.bak-<timestamp>`, then applies
  through the same writer. Only the `CVars` block is read, never `Window`.
- **First launch:** the import screen has a third slot for a `ship2ship.json` or `comboship.json` (it auto-detects both; `ComboSettingsImportResult::comboPath`).
  The launcher runs the same check on Import that the screen showed, for every slot. It filters the ComboShip file's
  CVars with the same scope and merges it as the lowest-priority base under 2Ship and SoH. `ConfigVersion` comes from
  the SoH file, else from the ComboShip file; without one, `RunVersionUpdates` would re-run every OoT updater over
  current settings (v2 wipes the Audio Editor's replaced sequences, v7 remaps bridge, Ganon's Boss Key and Triforce
  Hunt settings).
- **Not changed:** the stock OOT / MM Presets sidebars still exist in the per-game tabs.

## Settings > Both games (2026-11-25, branch `ultimate/bothmenu`)

One control that sets a setting in both games. Menu and config only: no CVar was renamed, and no save or seed format changed. Every per-game control stays in its game's tab and changes only its own game; nothing is hidden for being shared or linked.

- **Code:** `combo/gui/ComboBothGames.{h,cpp}` draws the group; `combo/gui/ComboLinkRows.h` holds the pair table; `combo/gui/ComboSettingsLink.{h,cpp}` copies a value to the other game and does the first-time merge. `ComboMenu.cpp` adds the "Both games" hub group (Settings scope, after "Settings") and calls `LinkSeedIfNeeded` each frame the menu is open. The Shared tab's own Graphics, Audio, Controls and General sidebars are unchanged.
- **Exact matches:** an explicit list in `ComboBothGames.cpp` (`kSharedItems`): `gCheats.NoClip`, `InfiniteHealth`, `InfiniteMagic`, `MoonJumpOnL`, `EasyFrameAdvance`, `SpeedModifier.Mode/Value/Btn`, `gEnhancements.Player.DashAfterRoll`, `gSettings.SimulatedInputLag`, `gSettings.LowResMode`. One CVar, so the group's control and both tabs' controls always agree. Dev-tool CVars (`gDeveloperTools.*`) are never listed.
- **Linked pairs (`kLinkRows`):** two CVars per row, with each game's default (OOT's cutscene skips default to on in a randomizer, MM's to off). The group draws the OOT control; for the camera, aiming and ocarina-stick rows OOT's control is custom-drawn, so the group draws MM's. When the drawn control changes, `LinkCopyToOtherGame` writes the other game's key(s) and runs that game's `*_MenuApplyCVarChange` (MM's second first-person sensitivity key follows `mm[0]`; OOT's first-person sensitivity master is switched on when MM's value arrives). Keys already equal in effect are not written. There is no live mirror: the old poll, the "Use one setting for both games" switch and `gCombo.LinkSettings` are gone (the stored key is simply unused).
- **Differing values:** when the two games use different values for a pair (an unset key counts as that game's default), a line under the control reads "Differs: Ocarina of Time X, Majora's Mask Y", with a tooltip that changing the control sets both. A change that leaves the drawn game's value as it was (for example a slider dragged back to the same value) writes nothing.
- **First-time merge:** `LinkSeedIfNeeded`, once per seed wave and config, the first time the menu is open with both games loaded, whether or not the old link was on. Wave 1 marker `gCombo.LinkSettingsPairsSeeded` (all rows except the cutscene skips); wave 2 marker `gCombo.LinkSettingsCutscenesSeeded` (the six cutscene skips), so a config that finished wave 1 in an earlier build still gets wave 2. Both are sibling leaves of the other `gCombo.LinkSettings*` names, and "Seeded" keeps them out of presets and imports. Judged on the values each game uses: a switch that is off by default in either game becomes on in both when it is on in either (an unset OOT cutscene skip counts as on, so MM's turns on too); any other pair copies the side that moved off its default, OOT winning when both moved. A pair that already agrees is never written. Each copied row is logged at info level.
- **Not linked, on purpose:** randomizer settings, dev tools, mod lists, per-game windows, MM-only and OOT-only systems; D-pad equips (the combo's own "D-pad item slots" setting writes both games); value sets that differ (Damage Multiplier, Mirrored World, Text Speed vs Fast Text, Climb Speed); MM's Fix Texture Overflow (defaults on in MM, off in SoH); destructive switches (Delete File on Death, Permanent Heart Loss).
- **Search:** each Both games control is listed first, labelled `[Both games] <tab>`, then each game's own result labelled by game. The existing OOT/MM dedupe by CVar is unchanged.
- **Presets:** `ComboPresetScope.h` already covers every linked CVar (`gEnhancements.`, `gCheats.`, `gSettings.Notifications.`, `gSettings.A11y`, camera and ocarina prefixes, `gNotifications.`); the markers are denied by the "Seeded" fragment. A preset writes both games' keys as stored, so a preset made with the games set differently shows "Differs" until a Both games control is used.

## Menu tidy-up, stage 1 (2026-11-26, branch `ultimate/menu-tidy`)

Menu layout only. No CVar, save or seed format changed, and the ports' own files are untouched; the ports' page labels get our names through an alias table.

- **Code:** `combo/gui/ComboMenuNav.{h,cpp}` builds the tree (the five tabs, each hub tab's groups and pages, which of a game's own pages its tab shows, the alias table). `combo/gui/ComboCrossGamePanels.{h,cpp}` holds the live cross-game switches. `ComboMenu.cpp` draws them and the search.
- **Tabs:** Settings, Both games, Ocarina of Time, Majora's Mask, Randomizer. Settings: General, Graphics, Audio, Controls, Presets, Import settings, then "Trackers and overlays" (Item, Check and Hint Trackers, OoT's Entrance Tracker, Timers, Input Viewer, Notifications) and "Online" (Anchor co-op, Discord). Sail and Crowd Control stay hidden.
- **Both games:** "Same setting in both" (the six pages of `ComboBothGames.cpp`) and "Cross-game": Items and forms, Shared health and ammo, Look, Back to back.
- **Moved out of Randomizer > Combo > Generate** (live CVars, read while playing, not seed settings): Transformations in Hyrule, Transformations in vanilla OoT, Form moves count as items, D-pad item slots, Open Bottle Shelf, Shared health, magic and ammo, Anchor color on every tunic; also Sync randomized cosmetics, and the loose "Majora's Mask HUD looks like Ocarina of Time's" checkbox. "Both Links use every item", "Logic counts form abilities" and "Lost Woods link" are seed settings and stay in Generate.
- **Renames (display only):** "Difficulty Options" is "Difficulty", "Cosmetic Editor" is "Cosmetics Editor", "Import from Ship2Ship or ComboShip" is "Import settings", "OOT Randomizer" and "MM Randomizer" are "Ocarina of Time" and "Majora's Mask". Our own text says "OoT".
- **Search:** also lists our own pages (an Open button jumps to the page) and the cross-game switches, skips every page the menu hides, and its breadcrumbs follow the new tree.
- **Saved state:** the menu keeps no tab or page in the config or `imgui.ini` (the window has `NoSavedSettings`; the tab and page are members of the menu object). An unknown tab falls back to Settings and an unknown page to the first page of its tab.
