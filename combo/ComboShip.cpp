// ComboShip - Unified Launcher for OOT (soh.dll) + MM (2ship.dll)
//
// Boot flow:
//   1. Load soh.dll + 2ship.dll and resolve exported functions
//   2. Ensure OOT archives exist (extract via SOH_Extract if missing)
//   3. Ensure MM archives exist (extract via MM_Extract if missing)
//   4. SOH_Init()    — OOT context + resource manager + window
//   5. SOH_RunMain() — blocks until OOT exits
//   6. MM_RunGame()  — MM reuses context/window via sComboTransitionActive (if triggered)
//   7. Cleanup

#include <iostream>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <array>
#include <string>
#include <vector>
#include <set>
#include <unordered_set>
#include <exception>
#include <cstdlib>
#include <atomic>
#include <ctime>
#ifndef _WIN32
#include <unistd.h> // _exit (shutdown watchdog)
#endif
#include <chrono>
#include <unordered_map>
#include <cstring>
#include <cstdio>
#include <map>
#include <thread>
#include <mutex>
#include <queue>
#include <deque>
#include <ctime>
#include <cstdio>
#include <random>
#include <algorithm>
#include <cctype>
#include <nlohmann/json.hpp>

// SDL_net.h pulls in SDL.h -> SDL_main.h, which #defines main -> SDL_main unless we opt out.
// ComboShip provides its own main(), so suppress SDL's entry-point hijack.
#define SDL_MAIN_HANDLED
#include <SDL2/SDL_net.h>

#include "rando/ComboApSeed.h"
#include "rando/ComboCrossGate.h"
#include "rando/ComboLostWoodsLink.h"
#include "rando/ComboMode.h"
#include "rando/CrossForeign.h"
#include "rando/CrossWorldRando.h"
#include "rando/ComboPlaythrough.h"
#include "rando/CrossHints.h"
#include "rando/CrossEntrance.h"
#include "rando/MasterQuestSeed.h"
#include "rando/ComboSeedFileType.h"
#include "net/ComboAnchorOutbox.h"   // co-op outbox rules (pure logic, unit-tested in combo/tests)
#include "net/ComboAnchorDelivery.h" // packet ids + dedup, ack markers, team-state request gate (ditto)
#include "net/ComboArchipelago.h"    // the Archipelago online client (its bookkeeping, ComboApSync.h, is unit-tested)
#include "gui/ComboApMenuApi.h"
#include "gui/ComboGenProgress.h"
#include "ComboExtract.h"
#include "ComboLauncherLog.h"
#include "ComboSettingsImport.h"
#include "ComboConfigTree.h"
#include "ComboPresetScope.h"
#include "ComboRelease.h"
#include "ComboSaveTiming.h"
#include "ComboContainerWriter.h"
#include "ComboSharedHealthSlots.h" // which slot each game's shared health state is (pure logic, unit-tested)
#include "discord/DiscordGameState.h"
#include "discord/DiscordPresence.h"

namespace ComboLog = ComboLauncherLog;

// Surfaces the real exception behind a silent terminate()/exit(3). With the shared dynamic
// CRT, exceptions thrown in soh.dll/2ship.dll propagate across the DLL boundary to here.
static void ComboTerminateHandler() {
    std::cerr << "[ComboShip] std::terminate";
    if (auto ep = std::current_exception()) {
        try {
            std::rethrow_exception(ep);
        } catch (const std::exception& e) { std::cerr << " — uncaught std::exception: " << e.what(); } catch (...) {
            std::cerr << " — uncaught non-std exception";
        }
    }
    std::cerr << std::endl;
    std::abort();
}

// Exits that skip static destructors. Left to them, the shared Ship::Context dies in an unspecified
// order across the modules: on macOS spdlog's registry goes first, ~Context logs through a freed
// logger, and closing the ROM extraction screen ended in a "quit unexpectedly" crash. Callers tear
// the Context down first where they can (ComboExitEarly), so config and log are still written.
[[noreturn]] static void ComboExitWithoutTeardown(int code) {
    std::cout.flush();
    std::cerr.flush();
    std::_Exit(code);
}

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <DbgHelp.h>
#pragma comment(lib, "dbghelp.lib")
#else
#include <dlfcn.h>
#endif

#ifdef __APPLE__
#include <mach-o/dyld.h> // _NSGetExecutablePath (see ComboExeDir)
#endif

#ifdef _WIN32
// Last-chance crash capture for the post-teardown window (FreeLibrary / CRT exit / static dtors),
// which libultraship's Context-dependent CrashHandler can't cover. Installed after deinit; writes
// module+symbol frames to combo_late_crash.txt. See docs/deviations/boot-shutdown.md.
static LONG WINAPI ComboLateCrashFilter(PEXCEPTION_POINTERS ex) {
    FILE* f = nullptr;
    fopen_s(&f, "combo_late_crash.txt", "w");
    if (!f) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    fprintf(f, "[ComboShip] late crash: exception 0x%08lX at %p\n", ex->ExceptionRecord->ExceptionCode,
            ex->ExceptionRecord->ExceptionAddress);

    HANDLE process = GetCurrentProcess();
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    SymInitialize(process, nullptr, TRUE);

    CONTEXT ctx = *ex->ContextRecord;
    STACKFRAME64 frame = {};
    frame.AddrPC.Offset = ctx.Rip;
    frame.AddrPC.Mode = AddrModeFlat;
    frame.AddrFrame.Offset = ctx.Rbp;
    frame.AddrFrame.Mode = AddrModeFlat;
    frame.AddrStack.Offset = ctx.Rsp;
    frame.AddrStack.Mode = AddrModeFlat;

    for (int i = 0; i < 64; i++) {
        if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, GetCurrentThread(), &frame, &ctx, nullptr,
                         SymFunctionTableAccess64, SymGetModuleBase64, nullptr) ||
            frame.AddrPC.Offset == 0) {
            break;
        }
        char module[MAX_PATH] = "???";
        HMODULE hMod = nullptr;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)frame.AddrPC.Offset, &hMod);
        if (hMod) {
            GetModuleFileNameA(hMod, module, sizeof(module));
        }
        char symBuf[sizeof(SYMBOL_INFO) + 256] = {};
        SYMBOL_INFO* sym = (SYMBOL_INFO*)symBuf;
        sym->SizeOfStruct = sizeof(SYMBOL_INFO);
        sym->MaxNameLen = 255;
        DWORD64 disp = 0;
        if (SymFromAddr(process, frame.AddrPC.Offset, &disp, sym)) {
            fprintf(f, "  %s + 0x%llx in %s\n", sym->Name, (unsigned long long)disp, module);
        } else {
            fprintf(f, "  0x%llx in %s\n", (unsigned long long)frame.AddrPC.Offset, module);
        }
    }
    fclose(f);
    return EXCEPTION_EXECUTE_HANDLER; // die quietly; the report is on disk
}
#endif

// ---------- Executable location ----------

// Directory holding the running executable, or empty if it can't be determined.
//
// The modules and the runtime tree sit next to the exe, and CWD is NOT a reliable anchor for
// either: a macOS .app launched from Finder starts with CWD "/", and on Windows a shortcut can set
// any working directory. The Linux AppImage sidesteps this by cd'ing to the data dir in AppRun
// (combo/linux/AppRun); a .app has no such wrapper script, so the launcher resolves it itself.
static std::filesystem::path ComboExeDir() {
#ifdef _WIN32
    // Wide API: the ANSI variant mangles non-ASCII install paths (e.g. accented user names) to '?'.
    wchar_t exe[MAX_PATH] = { 0 };
    if (GetModuleFileNameW(nullptr, exe, MAX_PATH))
        return std::filesystem::path(exe).parent_path();
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size); // first call reports the buffer size it needs
    std::string buf(size, '\0');
    if (size && _NSGetExecutablePath(buf.data(), &size) == 0) {
        // buf.c_str() rather than buf: `size` counts the NUL, which is inside the string's own data.
        // The path may also be a symlink or contain "..", so canonicalize — sibling lookups have to
        // land in the real directory. Fall back to the raw path if the file is somehow unreadable.
        const std::filesystem::path raw(buf.c_str());
        std::error_code ec;
        const auto real = std::filesystem::canonical(raw, ec);
        return ec ? raw.parent_path() : real.parent_path();
    }
#else
    std::error_code ec;
    if (const auto real = std::filesystem::canonical("/proc/self/exe", ec); !ec)
        return real.parent_path();
#endif
    return {};
}

// Absolute path to a sibling module, e.g. ComboModulePath("libsoh.dylib"). Falls back to the bare
// leafname, which LoadDll below anchors to "./" (correct whenever CWD is the exe dir).
//
// Windows is deliberately left as a bare name: LoadLibrary already searches the executable's own
// directory first, which is exactly where the deploy rules pin the DLLs, so re-rooting would only
// swap a working path for an untested one.
static std::string ComboModulePath(const char* leaf) {
#ifdef _WIN32
    return std::string(leaf);
#else
    const auto dir = ComboExeDir();
    return dir.empty() ? std::string(leaf) : (dir / leaf).string();
#endif
}

// ---------- DLL helpers ----------

#ifdef _WIN32
typedef HMODULE DllHandle;
static DllHandle LoadDll(const char* name) {
    return LoadLibraryA(name);
}
static void* GetSym(DllHandle h, const char* sym) {
    return (void*)GetProcAddress(h, sym);
}
static void FreeDll(DllHandle h) {
    FreeLibrary(h);
}
static std::string DllError() {
    return std::to_string(GetLastError());
}
#else
typedef void* DllHandle;
static DllHandle LoadDll(const char* name) {
    // A bare name would search the system library paths, not the launcher dir; the runtime
    // layout is portable (modules beside the executable, cwd == exe dir), so anchor it.
    // RTLD_GLOBAL is what lets Combo_ResolveSym use one process-wide lookup; the games build
    // with hidden visibility so only the combo ABI lands in the global namespace.
    std::string path = std::strchr(name, '/') ? name : std::string("./") + name;
    return dlopen(path.c_str(), RTLD_NOW | RTLD_GLOBAL);
}
static void* GetSym(DllHandle h, const char* sym) {
    return dlsym(h, sym);
}
static void FreeDll(DllHandle h) {
    dlclose(h);
}
static std::string DllError() {
    const char* e = dlerror();
    return e ? e : "unknown dlerror";
}
// AppImage: keep the bundle's LD_LIBRARY_PATH out of child processes (zenity, kdialog). glibc
// reads it once at startup, so our own dlopens are unaffected.
static void RestoreHostLibraryPath() {
    const char* host = std::getenv("COMBO_HOST_LD_LIBRARY_PATH");
    if (host == nullptr) {
        return;
    }
    if (host[0] != '\0') {
        setenv("LD_LIBRARY_PATH", host, 1);
    } else {
        unsetenv("LD_LIBRARY_PATH");
    }
}
#endif

// ---------- Function pointer types ----------

typedef void (*FnVoid)();
typedef bool (*FnExtract)(const char*);
typedef void (*FnRunMain)(int, char**);
typedef int (*FnInt)();
typedef ComboRando::BackToBack::OptionBits (*FnOptions)();
typedef void (*FnSetOptions)(ComboRando::BackToBack::OptionBits);
typedef void (*FnSetSaveCallback)(void (*)(int));
typedef void (*FnMMInitSave)(int);
typedef void (*FnSetSceneSwitchCallback)(void (*)(int));
typedef void (*FnMMRunGame)(int);
typedef void (*FnSOHDeinit)();
typedef void (*FnSOHPrepare)();
typedef void (*FnMMNotify)();
static FnVoid SOH_Init = nullptr;
static FnExtract SOH_Extract = nullptr;
static FnRunMain SOH_RunMain = nullptr;
static FnVoid MM_InitArchives = nullptr;
static FnExtract MM_Extract = nullptr;
static FnInt MM_ArchiveCount = nullptr;
static FnSetSaveCallback SOH_SetOnNewSaveCallback = nullptr;
static FnSetSaveCallback SOH_SetOnLoadSaveCallback = nullptr;
static FnSetSaveCallback SOH_SetOnExitSaveCallback = nullptr;
typedef void (*FnGetPlayerName)(unsigned char*);
static FnGetPlayerName SOH_GetCurrentPlayerName = nullptr;
// The quest of the save OOT is creating (ComboRando::kSohQuest*); valid inside the new-save callback.
static FnInt SOH_GetNewSaveQuest = nullptr;
// The quest the new save's OoT half was stored as (kSohQuestNormal or kSohQuestMaster); valid in the same callback.
static FnInt SOH_GetNewSaveStoredQuest = nullptr;
// The Back to back page's choices as the file select's new file takes them (ComboBackToBackSettings.h).
static FnOptions SOH_GetNewSaveBackToBackOptions = nullptr;
// Nonzero = the slot's MM half is missing/broken; nothing was loaded (see SaveManager_LoadSaveFile).
typedef int (*FnMMLoadSave)(int);
static FnMMLoadSave MM_LoadSaveForCombo = nullptr;
// ComboShip (#182): MM caches which slot's owl save its gSaveContext came from; tell it when the
// launcher replaces a slot's mm section underneath it.
typedef void (*FnMMInvalidateOwlBlob)(void);
static FnMMInvalidateOwlBlob MM_InvalidateOwlBlobSlot = nullptr;
// #89 resume-into-MM: drop out of OOT's loop before it runs a Play frame / tell MM how it was entered.
// SOH_IsOnFileSelect distinguishes a real file-select load from the OnLoadGame that TitleSetup fires
// on the MM->OOT return (which must not bounce the player straight back into MM).
typedef unsigned char (*FnIsOnFileSelect)();
static FnVoid SOH_ParkForComboMMResume = nullptr;
static FnMMInitSave MM_SetComboEntryIsResume = nullptr;
static FnIsOnFileSelect SOH_IsOnFileSelect = nullptr;
// OOT slot whose MM save is live in MM's dormant memory (-1 = none). Guards Combo_OnOOTSaveLoad
// against reloading stale disk state over MM's in-memory progress after round trips.
static int g_MmSaveInMemorySlot = -1;
static FnSetSceneSwitchCallback SOH_SetOnSceneSwitchCallback = nullptr;
static FnMMRunGame MM_RunGame = nullptr;
static FnSOHDeinit SOH_Deinit = nullptr;
static FnSOHDeinit SOH_DeinitWindowOnly = nullptr;

// Where the launcher's lines go when the game's log never took them: any error before SOH_Init, for one.
static constexpr const char* kBootLogFile = "logs/launcher-boot.log";

// Ends the launcher's link to the game's logger before the Context or its library goes away. Lines the logger never
// took are kept in kBootLogFile.
static void ComboCloseLauncherLog() {
    const auto unlogged = ComboLog::Instance().Detach();
    if (!unlogged.empty() && !ComboLog::AppendLines(kBootLogFile, unlogged)) {
        std::cerr << "Ship2Ship: could not write " << kBootLogFile << std::endl;
    }
}

// Exit after the window exists but before the games finished starting (the ROM extraction screen was
// closed, or SOH_Init threw): SOH_Deinit assumes a finished init, so tear down only the window half.
[[noreturn]] static void ComboExitEarly(int code) {
    ComboCloseLauncherLog();
    if (SOH_DeinitWindowOnly)
        SOH_DeinitWindowOnly();
    ComboExitWithoutTeardown(code);
}
static FnSOHPrepare SOH_PrepareForTransition = nullptr;
static FnMMNotify MM_NotifyComboTransition = nullptr;

typedef void (*FnMMSetReturnCb)(void (*)(int));
static FnMMSetReturnCb MM_SetOnComboReturnCallback = nullptr;
static bool g_pendingOOTReturn = false;

typedef void (*FnVoidArgless)(void);
static FnVoidArgless SOH_ResumeGame = nullptr;
static FnVoidArgless SOH_NotifyComboReturn = nullptr;

typedef void (*FnMMResume)(int);
static FnMMResume MM_ResumeGame = nullptr;
static FnVoidArgless MM_PrepareForTransition = nullptr;

// ComboShip (teleport songs): Entrance handoff
typedef int (*FnGetCrossTarget)(void); // consume-on-read, -1 = none
typedef void (*FnSetTargetEntrance)(int);
static FnGetCrossTarget SOH_GetPendingCrossTarget = nullptr;
static FnGetCrossTarget MM_GetPendingCrossTarget = nullptr;
static FnSetTargetEntrance SOH_SetTargetEntrance = nullptr;
static FnSetTargetEntrance MM_SetTargetEntrance = nullptr;

// ComboShip: headless static-data dump exports
typedef const char* (*FnDumpData)(void);
static FnDumpData SOH_DumpRandoStaticData = nullptr;
static FnDumpData MM_DumpRandoStaticData = nullptr;
static FnDumpData SOH_DumpRandoSettings = nullptr; // {cvar:value} OOT rando settings snapshot
static FnDumpData SOH_DumpEnabledTricks = nullptr; // [NameTag,...] the player's enabled OOT tricks
static FnDumpData MM_DumpRandoSettings = nullptr;  // {cvar:value} MM rando settings snapshot
static FnDumpData SOH_DumpRandoHintData = nullptr; // OOT hint text/options schema (cross-hint Phase 2)
// ComboShip: cross-hint Phase 3 — apply combo-generated hints + tell OOT whether this seed has any.
typedef void (*FnApplyHints)(const char*);
typedef void (*FnSetHintsPresent)(int);
static FnApplyHints SOH_ApplyComboHints = nullptr;
static FnSetHintsPresent SOH_SetComboHintsPresent = nullptr;
// #169: OOT's generation-completion hooks (cosmetics/audio randomize-on-gen) — combo's fill never
// reaches the vanilla fire site, so the launcher fires them itself (see Combo_FireGenRollHooksOnce).
static FnVoidArgless SOH_FireGenerationCompleteHooks = nullptr;
// Reload/remember-seed: restore settings + run the pool prep before re-applying saved placements.
typedef void (*FnVoidV)(void);
typedef void (*FnTakeStr)(const char*);
typedef void (*FnSetReloadCb)(int (*)(const char*));
static FnVoidV SOH_PrepRandoContext = nullptr;
static FnTakeStr SOH_RestoreRandoSettings = nullptr;
static FnTakeStr MM_RestoreRandoSettings = nullptr;
static FnTakeStr SOH_SetCheckPrices = nullptr;
static FnTakeStr MM_SetCheckPrices = nullptr;
static FnSetReloadCb SOH_SetOnComboReloadCallback = nullptr;
// Remembered spoiler path (CVAR_GENERAL("ComboSpoiler")) — soh owns the config, so the launcher goes
// through it rather than parsing ship2ship.json itself.
static FnTakeStr SOH_SetComboSpoilerPath = nullptr;
static FnDumpData SOH_GetComboSpoilerPath = nullptr;

// ComboShip merged per-slot save container: setters that push the launcher's save-IO callbacks into
// each DLL, plus the once-per-load push of the baked combo rando (foreign map + cross-hints).
typedef void (*FnSetComboSaveIO)(ComboRando::FnComboReadSave, ComboRando::FnComboWriteSave);
static FnSetComboSaveIO SOH_SetComboSaveIO = nullptr;
static FnSetComboSaveIO MM_SetComboSaveIO = nullptr;
// Optional: the getter behind each game's save-timing log line (ComboSaveTiming::ContainerIoStats).
typedef void (*FnSetContainerIoStatsGetter)(ComboSaveTiming::FnGetContainerIoStats);
static FnSetContainerIoStatsGetter SOH_SetContainerIoStatsGetter = nullptr;
static FnSetContainerIoStatsGetter MM_SetContainerIoStatsGetter = nullptr;
// Optional: the per-frame call that hands the launcher gCombo.Debug.SyncSaveWrites and takes the save writer's report
// for the game's log (Combo_ContainerWriterFrame).
typedef void (*FnSetContainerWriterFrame)(ComboSaveTiming::FnContainerWriterFrame);
static FnSetContainerWriterFrame SOH_SetContainerWriterFrame = nullptr;
static FnSetContainerWriterFrame MM_SetContainerWriterFrame = nullptr;
// Optional: the smaller read MM's live save uses (Combo_ReadGameSaveForLiveWrite).
typedef void (*FnSetComboLiveWriteRead)(ComboRando::FnComboReadSaveForLiveWrite);
static FnSetComboLiveWriteRead MM_SetComboLiveWriteRead = nullptr;
static FnTakeStr SOH_LoadComboRando = nullptr;
static FnTakeStr MM_LoadComboRando = nullptr;
// OOT file-select "copy file": whole-container copy (both games + rando) through the launcher.
typedef void (*FnSetCopyContainer)(void (*)(int, int));
static FnSetCopyContainer SOH_SetCopyContainer = nullptr;
// OOT polls this each frame (main thread) for slots whose container was backed up for a release mismatch.
typedef void (*FnSetOutdatedSaveNotice)(int (*)());
static FnSetOutdatedSaveNotice SOH_SetOutdatedSaveNotice = nullptr;

// ComboShip: OOT forced placements (Link's Pocket etc.) the static dump can't carry — see
// SOH_GetForcedPlacements. Seed-parameterized so the pick is deterministic per generated seed.
typedef const char* (*FnGetForced)(uint32_t);
static FnGetForced SOH_GetForcedPlacements = nullptr;

// ComboShip: eager MM boot at startup (replaces the headless MM_InitRandoLogic warm-up).
static FnVoidArgless MM_BootForCombo = nullptr;
static FnVoidArgless SOH_ResumeForeground = nullptr;
static FnVoidArgless MM_Deinit = nullptr;

typedef void (*FnComboUIRegister)(void);
static DllHandle comboUIModule = nullptr;
static FnComboUIRegister ComboUI_Register = nullptr;

// ComboShip: tracker visibility follows the active game (see combo/gui/ComboTrackerVisibility.cpp).
typedef void (*FnComboUIForeground)(int);
static FnComboUIForeground ComboUI_OnForegroundGame = nullptr;
static FnComboUIRegister ComboUI_RestoreTrackerIntent = nullptr;

// ComboShip: hand comboui the launcher-owned Anchor roster getter (the room window reads it).
typedef void (*FnComboUISetRosterProvider)(const char* (*)());
static FnComboUISetRosterProvider ComboUI_SetAnchorRosterProvider = nullptr;

// ComboShip (#165): hand comboui the launcher-owned per-slot notes accessors (combo.notes).
typedef void (*FnComboUISetNotesStore)(const char* (*)(int), void (*)(int, const char*));
static FnComboUISetNotesStore ComboUI_SetNotesStore = nullptr;

// ComboShip (#164): combo Hint Tracker — push the slot's hints slice + read state into comboui, and
// receive reveal reports back from both game DLLs.
typedef void (*FnComboUISetHintTrackerData)(int, const char*, const char*);
static FnComboUISetHintTrackerData ComboUI_SetHintTrackerData = nullptr;
typedef void (*FnSetHintRevealOot)(void (*)(int, const char*));
static FnSetHintRevealOot SOH_SetComboHintRevealCb = nullptr;
typedef void (*FnSetHintRevealMm)(void (*)(int, int, int, const char*, const char*));
static FnSetHintRevealMm MM_SetComboHintRevealCb = nullptr;

// ComboShip (#173): combo-owned overlay timers. MM's play time is wall clock between flushes, so it
// must be paused/resumed across every game swap or the time spent in OOT lands in MM's save.
typedef void (*FnComboUISetInt)(int);
static FnComboUISetInt ComboUI_SetComboComplete = nullptr;
static FnVoidArgless MM_ComboPausePlaytime = nullptr;
static FnVoidArgless MM_ComboResumePlaytime = nullptr;

// ComboShip (#169): combo-owned OOT->MM cosmetic color sync (combo/gui/ComboCosmeticsSync.cpp). The
// gate predicate is exported too, so the launcher never duplicates the CVar reads.
static FnVoidArgless ComboUI_SyncRandomizedCosmetics = nullptr;
typedef int (*FnComboUIGate)(void);
static FnComboUIGate ComboUI_CosmeticsSyncGateEnabled = nullptr;
// Per-seed latch for the gen-roll hooks (comboui owns it — the exe has no CVar API). 1 = not rolled yet.
typedef int (*FnClaimGenRollSeed)(unsigned long long);
static FnClaimGenRollSeed ComboUI_ClaimGenRollSeed = nullptr;

// ComboShip (#169): fire OOT's generation-completion hooks at most once per seed per machine, so the
// silent auto-load on every boot cannot re-roll over cosmetic/audio edits the user made by hand.
// force = fresh generation: still claim the seed (so later loads of it leave manual edits alone) but
// roll regardless, keeping vanilla's unconditional gen-only semantics.
static void Combo_FireGenRollHooksOnce(uint64_t masterSeed, bool force = false) {
    if (!SOH_FireGenerationCompleteHooks)
        return;
    const bool claimed = ComboUI_ClaimGenRollSeed && ComboUI_ClaimGenRollSeed(masterSeed);
    if (claimed || force)
        SOH_FireGenerationCompleteHooks();
}

// ComboShip-owned unified ROM extraction (see ComboExtract.h). The split init lets us create the
// shared window from soh.o2r before any ROM exists, run the extraction screen, then finish.
static FnVoid SOH_InitWindowOnly = nullptr;
static FnVoid SOH_FinishInit = nullptr;
static ComboFnValidateRom SOH_ValidateRom = nullptr;
static ComboFnValidateRom SOH_ClassifyRom = nullptr;
static ComboFnRomQuest SOH_GetRomQuest = nullptr;
static ComboFnStartExtraction SOH_StartExtraction = nullptr;
static ComboFnGetProgress SOH_GetExtractionProgress = nullptr;
static ComboFnValidateRom MM_ValidateRom = nullptr;
static ComboFnValidateRom MM_ClassifyRom = nullptr;
static ComboFnStartExtraction MM_StartExtraction = nullptr;
static ComboFnGetProgress MM_GetExtractionProgress = nullptr;
static ComboFnRunExtraction ComboUI_RunExtraction = nullptr;
// Remove a ROM archive extracted under another COMBO_EPOCH; 1 = it was outdated.
static FnInt SOH_RemoveOutdatedRomArchives = nullptr;
static FnInt MM_RemoveOutdatedRomArchive = nullptr;
// The launcher's way into the game's log (soh/soh/Enhancements/combo/ComboLauncherLog.cpp): 1 = logged, 0 = no logger
// yet.
typedef int (*FnLauncherLog)(int level, const char* message);
static FnLauncherLog SOH_LauncherLog = nullptr;

// ComboShip-owned first-launch settings import (see ComboSettingsImport.h). comboui renders the
// screen; soh applies the launcher-merged config to the live Config.
static ComboFnRunSettingsImport ComboUI_RunSettingsImport = nullptr;
static ComboFnApplyImportedConfig SOH_ApplyImportedConfig = nullptr;

// ComboShip: per-game reachability oracle exports
typedef void (*FnOracleVoid)(void);
typedef void (*FnOracleSetItems)(const char*);
typedef const char* (*FnOracleGetChecks)(void);
typedef void (*FnOraclePlaceItem)(const char*, const char*);
typedef uint8_t (*FnOracleGetPortalOpen)(void);

static FnOracleVoid Combo_SOH_Rando_Reset = nullptr;
static FnOracleSetItems Combo_SOH_Rando_SetOwnedItems = nullptr;
static FnOracleGetChecks Combo_SOH_Rando_GetReachableChecks = nullptr;
static FnOraclePlaceItem Combo_SOH_Rando_PlaceItem = nullptr;
// OOT->MM portal gate (Happy Mask Shop region access) — see CrossWorldRando.h.
static FnOracleGetPortalOpen Combo_SOH_Rando_GetPortalOpen = nullptr;
// Cross-game teleport-song logic bits. Optional: null = those songs stay out of logic.
typedef uint32_t (*FnOracleGetCrossOut)(void);
static FnOracleGetCrossOut Combo_SOH_Rando_GetCrossOut = nullptr;
static FnOracleGetCrossOut Combo_MM_Rando_GetCrossOut = nullptr;

static FnOracleVoid Combo_MM_Rando_Reset = nullptr;
static FnOracleSetItems Combo_MM_Rando_SetOwnedItems = nullptr;
static FnOracleGetChecks Combo_MM_Rando_GetReachableChecks = nullptr;
static FnOraclePlaceItem Combo_MM_Rando_PlaceItem = nullptr;
static FnOracleVoid Combo_MM_Rando_Restore = nullptr;

// ComboShip (#90): OOT entrance shuffle — the combo generator never runs native Fill(), so the
// entrance options need this explicit headless shuffle + an informational spoiler dump.
typedef int (*FnShuffleEntrances)(uint64_t);
static FnShuffleEntrances SOH_ShuffleEntrancesForCombo = nullptr;
// full-coop-sync §B1: MM entrance randomizer (graph dump + override push) and the combo ER settings.
static FnDumpData MM_DumpEntranceGraph = nullptr;
static FnTakeStr MM_SetEntranceOverrides = nullptr;
// §B2 cross-game entrances.
static FnDumpData SOH_DumpEntranceGraph = nullptr, Combo_SOH_Rando_GetCrossExits = nullptr,
                  Combo_MM_Rando_GetCrossExits = nullptr;
static FnTakeStr SOH_SetCrossEntrances = nullptr, MM_SetCrossEntrances = nullptr;
static ComboRando::CrossAttempt g_Cross; // last generation attempt's cross layout (worker thread)
static ComboRando::CrossSettings g_CrossSettings;
static FnDumpData SOH_ReadComboEntranceCVars = nullptr;
static ComboRando::MmEntranceAttempt g_MmEntrances; // last generation attempt's MM layout (worker thread)
static ComboRando::EntranceSettings g_MmEntranceSettings;

static bool g_genUnifiedInventory = false; // the menu setting a generation runs with (worker thread)
static bool Combo_ReadUnifiedInventorySetting() {
    if (!SOH_ReadComboEntranceCVars)
        return false;
    try {
        return nlohmann::json::parse(SOH_ReadComboEntranceCVars()).value("unifiedInventory", false);
    } catch (...) {
        ComboLog::Caught("reading the Unified Inventory setting", true);
        return false;
    }
}

// Seed-bound logic switch (gCombo.Rando.FormLogicCredit): MM's Zora / Goron Masks count as Hyrule abilities in logic.
static bool g_genFormLogicCredit = false; // the menu setting a generation runs with (worker thread)
static bool Combo_ReadFormLogicCreditSetting() {
    if (!SOH_ReadComboEntranceCVars)
        return false;
    try {
        return nlohmann::json::parse(SOH_ReadComboEntranceCVars()).value("formLogicCredit", false);
    } catch (...) {
        ComboLog::Caught("reading the form logic setting", true);
        return false;
    }
}

// Seed-bound (gCombo.LostWoodsLink, ComboLostWoodsLink.h): the walk between the games through the Lost Woods is the
// OOT->MM portal in logic.
static bool g_genLostWoodsLink = false; // the menu setting a generation runs with (worker thread)
static bool Combo_ReadLostWoodsLinkSetting() {
    const bool dflt = ComboRando::LostWoodsLink::kDefault != 0;
    if (!SOH_ReadComboEntranceCVars)
        return dflt;
    try {
        return nlohmann::json::parse(SOH_ReadComboEntranceCVars()).value(ComboRando::LostWoodsLink::kSeedKey, dflt);
    } catch (...) {
        ComboLog::Caught("reading the Lost Woods link setting", true);
        return dflt;
    }
}

static ComboRando::CrossSettings Combo_ReadCrossSettings() {
    if (!SOH_ReadComboEntranceCVars)
        return {};
    try {
        return ComboRando::CrossSettings::FromJson(
            nlohmann::json::parse(SOH_ReadComboEntranceCVars()).value("cross", nlohmann::json::object()));
    } catch (...) {
        ComboLog::Caught("reading the cross-game entrance settings", true);
        return {};
    }
}
// Before each attempt's OOT shuffle: put back every door the previous attempt crossed (SoH's own unshuffle does
// not know about them).
static void Combo_UndoCrossEntrances() {
    if (SOH_SetCrossEntrances)
        SOH_SetCrossEntrances("{}");
    if (MM_SetCrossEntrances)
        MM_SetCrossEntrances("{}");
    ComboRando::ActiveCrossEntrances() = {};
}
static ComboRando::CrossAttempt Combo_ShuffleCrossForAttempt(const ComboRando::CrossSettings& cs,
                                                             const nlohmann::json& mmOverrides, uint32_t seed) {
    return ComboRando::ShuffleCrossEntrancesForAttempt(
        SOH_DumpEntranceGraph, SOH_SetCrossEntrances, MM_DumpEntranceGraph, MM_SetCrossEntrances,
        Combo_SOH_Rando_GetCrossExits, Combo_MM_Rando_GetCrossExits, mmOverrides, cs, seed);
}

static ComboRando::EntranceSettings Combo_ReadMmEntranceSettings() {
    if (!SOH_ReadComboEntranceCVars)
        return {};
    try {
        return ComboRando::EntranceSettings::FromJson(
            nlohmann::json::parse(SOH_ReadComboEntranceCVars()).value("mm", nlohmann::json::object()));
    } catch (...) {
        ComboLog::Caught("reading the MM entrance settings", true);
        return {};
    }
}
static FnDumpData SOH_DumpEntranceOverrides = nullptr;

// ---------- ComboShip merged per-slot save container (Save/file{N+1}.combosav) ----------
// One JSON file per slot holds both games' saves verbatim + combo metadata (completion + baked rando).
// The launcher mediates every per-slot read/write through Combo_ReadGameSave/Combo_WriteGameSave
// (pushed into each DLL at boot), so the in-process cache stays authoritative: every read in the process comes from
// it, never from the file, once a slot is loaded. Single mutex serializes OOT's thread-pool writes, MM's writes, and
// Anchor cross-writes over the cache. A write serializes the slot under it and hands the text to the save writer
// thread (combo/ComboContainerWriter.h: temp+rename, never torn on crash), which puts it on disk outside the mutex; the
// header says how erases, uncached reads and quit are ordered behind it. Each container carries "comboRelease"
// (COMBO_RELEASE_VERSION); a container from a different major.minor is backed up to .bak and recreated — the
// launcher is the sole save-compat gate. See docs/deviations/boot-shutdown.md.
static std::mutex g_containerMutex;
static std::map<int, nlohmann::json> g_containerCache;
// The slot each game's shared health state came from (combo/ComboSharedHealthSlots.h); guarded by g_containerMutex.
static ComboHealth::SlotOwnership g_comboHealthSlots;
// Slots whose container was backed up for a COMBO_RELEASE_VERSION mismatch; guarded by g_containerMutex.
// OOT drains it on the main thread (Combo_TakeEvictionNotice) to surface a popup.
static std::vector<int> g_evictedSlots;
// Lets the per-frame poll skip g_containerMutex, which a save write on another thread can hold for tens of ms.
static std::atomic<bool> g_hasEvictedSlots{ false };
// What the last container read or write on this thread cost; each game reads it back for its save-timing log line.
static thread_local ComboSaveTiming::ContainerIoStats tl_containerIoStats;
static const ComboSaveTiming::ContainerIoStats* Combo_GetContainerIoStats() {
    return &tl_containerIoStats;
}
// gCombo.Debug.SyncSaveWrites, as the game in play last handed it over (Combo_ContainerWriterFrame, every frame): the
// launcher links no CVar store, and container writes run on several threads.
static std::atomic<bool> g_syncSaveWrites{ false };
static void Combo_ContainerWriterFrame(int syncWrites, ComboSaveTiming::ContainerWriterReport* out) {
    g_syncSaveWrites.store(syncWrites != 0);
    if (out != nullptr)
        ComboContainerIo::SharedWriter().TakeReport(out);
}

static int g_foregroundGame = 0; // ComboRando::GAME_OOT at startup (shared health: only it writes combo.health)
// Single place the foreground game changes, so every transition point notifies comboui consistently.
static void Combo_SetForegroundGame(int game) {
    // #173: MM only accrues play time while it is foreground. OOT owns the foreground at startup.
    static int sPrevGame = ComboRando::GAME_OOT;
    if (sPrevGame == ComboRando::GAME_MM && MM_ComboPausePlaytime)
        MM_ComboPausePlaytime();
    if (game == ComboRando::GAME_MM && MM_ComboResumePlaytime)
        MM_ComboResumePlaytime();
    sPrevGame = game;
    g_foregroundGame = game;
    if (ComboUI_OnForegroundGame)
        ComboUI_OnForegroundGame(game);
}

static std::filesystem::path ComboContainerPath(int fileNum) {
    return ComboRando::ContainerPath(fileNum); // anchored: see ComboRando::DataDir
}

// Only the three real save slots have a container. Callbacks reached from a game's gSaveContext.fileNum
// can carry 0xFF (no save loaded) or 0xFE (Boss Rush) — those must never create a phantom container.
static bool ComboIsValidSlot(int fileNum) {
    return fileNum >= 0 && fileNum <= 2;
}

// Reads a container file into j; false, with j untouched, when it cannot be opened or is not a whole JSON object.
static bool ReadContainerJson(const std::filesystem::path& file, nlohmann::json& j) {
    std::ifstream in(file);
    if (!in.is_open())
        return false;
    try {
        nlohmann::json read;
        in >> read;
        if (!read.is_object())
            return false;
        j = std::move(read);
        return true;
    } catch (...) {
        ComboLog::Caught("reading the save container " + file.string());
        return false;
    }
}

// For a slot whose container is missing: a write whose rename failed after it removed the container
// (ComboContainerWriter.h, WriteContainerFile) left the slot in its temp file, written whole before the rename. Reads
// that as a container and moves it into place; source says where the data is now. A temp file a crash cut short does
// not parse and is left alone, as before. An erase removes the temp file with the container (EraseComboContainer), and
// a copy never reads its destination from disk, so neither can bring old data back through here.
static bool RecoverContainerFromTemp(int fileNum, const std::filesystem::path& path, nlohmann::json& j,
                                     std::filesystem::path& source) {
    const auto tmp = ComboContainerIo::TempPathOf(path);
    std::error_code ec;
    if (!std::filesystem::exists(tmp, ec) || !ReadContainerJson(tmp, j))
        return false;
    const auto moveIntoPlace = [&](std::error_code& e) { std::filesystem::rename(tmp, path, e); };
    moveIntoPlace(ec);
    ComboContainerIo::RetryWhileHeld(moveIntoPlace, ec);
    source = ec ? tmp : path;
    std::string notice =
        "slot " + std::to_string(fileNum) + ": its container was missing; recovered it from " + tmp.filename().string();
    if (ec)
        notice += ", which cannot be moved into place (" + ec.message() + "); the next save writes the container";
    ComboLog::Warn() << "[ComboShip] WARNING: " << notice;
    ComboContainerIo::SharedWriter().NoteRecovered(notice);
    return true;
}

// Hold g_containerMutex. Returns a ref into the cache; loads from disk or creates a fresh container.
static nlohmann::json& LoadOrCreateContainer(int fileNum) {
    auto it = g_containerCache.find(fileNum);
    if (it != g_containerCache.end())
        return it->second;
    nlohmann::json j;
    auto path = ComboContainerPath(fileNum);
    // An erased slot can still have its last write going: read (and rename aside) only what it leaves on disk.
    const bool slotIdle = ComboContainerIo::SharedWriter().WaitIdle(fileNum);
    std::error_code ec;
    bool existed = std::filesystem::exists(path, ec);
    const bool knownMissing = !existed && !ec;
    bool parsed = ReadContainerJson(path, j);
    std::filesystem::path source = path; // the file the container was read from
    // Not while a thread left writing the slot at quit still owns its temp file (slotIdle false).
    if (knownMissing && !parsed && slotIdle && RecoverContainerFromTemp(fileNum, path, j, source))
        existed = parsed = true;
    // Never silently overwrite an existing-but-unreadable container: a fresh cache entry would drop
    // the other game's section on the next write. Preserve the file aside, then start fresh.
    if (existed && !parsed) {
        std::filesystem::rename(path, path.string() + ".corrupt-" + std::to_string(std::time(nullptr)), ec);
    }
    // COMBO_RELEASE_VERSION gate (major.minor only; patch releases keep saves): a container from a
    // different release is outdated. Back it up aside and start fresh; record the slot so OOT can
    // surface a popup on its main thread.
    if (parsed) {
        auto rel = j.find("comboRelease");
        if (rel == j.end() || !rel->is_string() ||
            ComboAnchorCore::ReleaseMajorMinor(rel->get<std::string>()) !=
                ComboAnchorCore::ReleaseMajorMinor(COMBO_RELEASE_VERSION)) {
            std::filesystem::rename(source, path.string() + "-" + std::to_string(std::time(nullptr)) + ".bak", ec);
            g_evictedSlots.push_back(fileNum); // caller holds g_containerMutex
            g_hasEvictedSlots = true;
            parsed = false;
        }
    }
    // ComboShip (#165): one-time migrate SoH's per-save notes into combo.notes. Absent-key gate only,
    // so a deliberately cleared combo note is never re-migrated.
    if (parsed && !(j.contains("combo") && j["combo"].is_object() && j["combo"].contains("notes"))) {
        try {
            auto& pn = j.at("oot").at("sections").at("itemTrackerData").at("data").at("personalNotes");
            if (pn.is_string() && !pn.get<std::string>().empty())
                j["combo"]["notes"] = pn;
        } catch (const nlohmann::json::exception&) {
            // oot section absent/null — nothing to migrate
        } catch (...) { ComboLog::Caught("migrating the OoT notes of " + path.string()); }
    }
    if (!parsed)
        j = nlohmann::json{ { "comboVersion", 1 }, { "comboRelease", COMBO_RELEASE_VERSION },
                            { "slot", fileNum },   { "oot", nullptr },
                            { "mm", nullptr },     { "combo", nlohmann::json::object() } };
    return g_containerCache.emplace(fileNum, std::move(j)).first->second;
}

// Hold g_containerMutex. Serialize the cached container and hand it to the save writer thread, or write it here when
// gCombo.Debug.SyncSaveWrites is on or the writer cannot take it (ComboContainerWriter.h).
static void FlushContainer(int fileNum) {
    auto it = g_containerCache.find(fileNum);
    if (it == g_containerCache.end())
        return;
    ComboSaveTiming::Stopwatch timer;
    it->second["comboRelease"] = COMBO_RELEASE_VERSION; // every write carries the current release
    std::string text = it->second.dump();
    tl_containerIoStats.containerDumpMs = timer.Lap();
    tl_containerIoStats.containerBytes = text.size();
    const auto path = ComboContainerPath(fileNum);
    auto& writer = ComboContainerIo::SharedWriter();
    if (!g_syncSaveWrites.load()) {
        const ComboContainerIo::Writer::Handover handover = writer.Enqueue(fileNum, path, std::move(text));
        if (handover.accepted) {
            tl_containerIoStats.queuedWrites = handover.queued;
            tl_containerIoStats.replacedUnwritten = handover.replaced;
            return;
        }
    }
    // What the thread still has of this slot is older than this snapshot.
    if (!writer.CancelAndWait(fileNum)) {
        const std::string error = "save container of slot " + std::to_string(fileNum) +
                                  " not written: the save writer was left writing that slot at quit";
        ComboLog::Error() << "[ComboShip] ERROR: " << error;
        writer.NoteCallerFailed(error);
        return;
    }
    const ComboContainerIo::FileWriteResult result = ComboContainerIo::WriteContainerFile(path, text);
    tl_containerIoStats.syncWrite = true;
    tl_containerIoStats.openMs = result.io.openMs;
    tl_containerIoStats.fileWriteMs = result.io.fileWriteMs;
    tl_containerIoStats.renameMs = result.io.renameMs;
    writer.NoteCallerWrite(result);
}

// OOT (main thread) polls this each frame via SOH_SetOutdatedSaveNotice: pops the next slot whose
// container was backed up for a release mismatch, or -1 if none. Mirrors the SOH_SetCopyContainer wiring.
static int Combo_TakeEvictionNotice() {
    if (!g_hasEvictedSlots)
        return -1;
    std::lock_guard<std::mutex> lk(g_containerMutex);
    if (g_evictedSlots.empty())
        return -1;
    int slot = g_evictedSlots.front();
    g_evictedSlots.erase(g_evictedSlots.begin());
    g_hasEvictedSlots = !g_evictedSlots.empty();
    return slot;
}

static void EraseComboContainer(int slot) {
    {
        std::lock_guard<std::mutex> lk(g_containerMutex);
        g_containerCache.erase(slot);
        // MM's dormant save is now stale: leave it marked resident and the next load skips re-reading it,
        // and any dormant MM write would put the erased save back into the slot.
        if (g_MmSaveInMemorySlot == slot)
            g_MmSaveInMemorySlot = -1;
        // A shared health state taken from the erased file belongs to no file now: a new file in this slot must not
        // keep it or store it (#30).
        g_comboHealthSlots.Forget(slot);
        // The slot's waiting snapshot is dropped and its write in progress waited out, or it would put the file back.
        auto& writer = ComboContainerIo::SharedWriter();
        writer.CancelAndWait(slot);
        // The temp file goes too: LoadOrCreateContainer would recover the erased slot from it.
        const std::string problem = ComboContainerIo::DiscardContainerFiles(ComboContainerPath(slot));
        if (!problem.empty()) {
            const std::string error = "erasing slot " + std::to_string(slot) + ": " + problem;
            ComboLog::Error() << "[ComboShip] ERROR: " << error;
            writer.NoteCallerFailed(error);
        }
    }
    // ComboShip (#182): MM caches which slot's owl save its gSaveContext came from; the section it
    // named is gone. Outside the lock — the DLL must never re-enter the container.
    if (MM_InvalidateOwlBlobSlot)
        MM_InvalidateOwlBlobSlot();
    // ComboShip (#164): clear the Hint Tracker outside the lock — its push path re-takes the mutex, and
    // the window would otherwise keep showing the deleted slot's hints on the file-select screen.
    if (ComboUI_SetHintTrackerData)
        ComboUI_SetHintTrackerData(-1, "", "");
}

// Copy a whole slot (both games + baked rando) — OOT file-select "copy file". Registered into OOT
// via SOH_SetCopyContainer; the .combosav has no per-game file to copy, so the launcher owns it.
static void Combo_CopyContainer(int from, int to) {
    {
        std::lock_guard<std::mutex> lk(g_containerMutex);
        nlohmann::json copy = LoadOrCreateContainer(from); // deep copy of the source container
        copy["slot"] = to;
        // Never read from disk: whatever the destination's files hold, its write below replaces.
        g_containerCache[to] = std::move(copy);
        if (g_MmSaveInMemorySlot == to)
            g_MmSaveInMemorySlot = -1; // the destination's MM save just changed under us
        g_comboHealthSlots.Forget(to); // so did its shared health: the next read takes the copied combo.health
        FlushContainer(to);
    }
    // ComboShip (#182): the destination's owl save came from the donor, so MM's descent cache is wrong.
    if (MM_InvalidateOwlBlobSlot)
        MM_InvalidateOwlBlobSlot();
}

// Launcher-provided save IO, pushed into each DLL. game: 0=OOT,1=MM (GameId); fileNum 0-based.
// Returns the section JSON in a thread_local buffer (OOT may read off the main thread), "" if absent.
// Shared bottles (owner ruling 2026-11-12): each game's Bottle Shelf + mirrored count ride in the container
// next to that game's save, read and written at exactly the same moments as the save itself.
typedef const char* (*FnShelfGet)(void);
typedef void (*FnShelfSet)(const char*);
static FnShelfGet SOH_BottleShelfGetState = nullptr, MM_BottleShelfGetState = nullptr;
static FnShelfSet SOH_BottleShelfSetState = nullptr, MM_BottleShelfSetState = nullptr;
// One health bar for both games (owner ruling 2026-11-13, combo/ComboSharedHealth.h): combo.health in the container.
// Only the FOREGROUND game's writes carry it (a dormant game's background save must not roll it back).
static FnShelfGet SOH_ComboHealthGetState = nullptr, MM_ComboHealthGetState = nullptr;
static FnShelfSet SOH_ComboHealthSetState = nullptr, MM_ComboHealthSetState = nullptr;

// The game whose shared health is live (the one being played); kept by ComboAnchor::SetActiveGame.
static int g_comboHealthActiveGame = 0;
// The "Shared health, magic and ammo" menu switch (gCombo.Shared.HealthMagicAmmo, off by default). The CVar store is
// one instance across the exe and both DLLs, so soh answers for both games.
static int (*SOH_ComboSharedHealthEnabled)(void) = nullptr;
static bool Combo_SharedHealthOn() {
    return SOH_ComboSharedHealthEnabled && SOH_ComboSharedHealthEnabled() != 0;
}

// A reference, not a copy: the combo object holds the slot's baked seed, too big to copy on every save read.
static const nlohmann::json& ComboObjectOf(const nlohmann::json& c) {
    static const nlohmann::json kNone = nlohmann::json::object();
    auto it = c.find("combo");
    return (it != c.end() && it->is_object()) ? *it : kNone;
}

// Of a stored owl blob, the three fields MM's live save carries over into the refreshed blob. A blob not shaped the way
// that code reads it is returned whole, so MM fails on it exactly as it would on the stored one.
static nlohmann::json ComboMmOwlBlobCarriedFields(const nlohmann::json& owl) {
    auto save = owl.find("save");
    if (save == owl.end() || !save->is_object()) {
        return owl;
    }
    nlohmann::json kept = nlohmann::json::object();
    if (auto isOwlSave = save->find("isOwlSave"); isOwlSave != save->end()) {
        kept["isOwlSave"] = *isOwlSave;
    }
    if (auto ship = save->find("shipSaveInfo"); ship != save->end()) {
        if (!ship->is_object()) {
            return owl;
        }
        nlohmann::json shipKept = nlohmann::json::object();
        for (const char* field : { "pauseSaveEntrance", "respawn" }) {
            if (auto f = ship->find(field); f != ship->end()) {
                shipKept[field] = *f;
            }
        }
        kept["shipSaveInfo"] = std::move(shipKept);
    }
    return nlohmann::json{ { "save", std::move(kept) } };
}

// What MM's live save reads of its stored section (SaveManager_WriteCurrentSave in 2ship's SaveManager.cpp): that write
// replaces newCycleSave.save with the live save, and the owl blob with the live state or nothing, so neither is handed
// over; of the blob only the fields the write keeps, and only when the live state descends from it. MM ends up with
// the same document it would have built from the whole section, without dumping and parsing two whole saves.
static nlohmann::json ComboMmSectionForLiveWrite(const nlohmann::json& mm, bool keepOwlBlobFields) {
    if (!mm.is_object()) {
        return mm;
    }
    nlohmann::json out = nlohmann::json::object();
    for (auto it = mm.begin(); it != mm.end(); ++it) {
        const nlohmann::json& value = it.value();
        if (it.key() == "newCycleSave" && value.is_object()) {
            nlohmann::json rest = nlohmann::json::object();
            for (auto f = value.begin(); f != value.end(); ++f) {
                if (f.key() != "save") {
                    rest[f.key()] = f.value();
                }
            }
            out[it.key()] = std::move(rest);
        } else if (it.key() == "owlSave" && value.is_object()) {
            out[it.key()] = keepOwlBlobFields ? ComboMmOwlBlobCarriedFields(value) : nlohmann::json::object();
        } else {
            out[it.key()] = value;
        }
    }
    return out;
}

enum class ComboSectionView { kWhole, kMmLiveWrite, kMmLiveWriteWithOwlBlob };

static const char* Combo_ReadGameSaveAs(int game, int fileNum, ComboSectionView view) {
    // No container exists for a sentinel fileNum - see ComboIsValidSlot.
    if (!ComboIsValidSlot(fileNum))
        return "";
    thread_local std::string buf;
    tl_containerIoStats = {};
    ComboSaveTiming::Stopwatch timer;
    std::lock_guard<std::mutex> lk(g_containerMutex);
    tl_containerIoStats.lockWaitMs = timer.Lap();
    auto& c = LoadOrCreateContainer(fileNum);
    const char* key = (game == ComboRando::GAME_OOT) ? "oot" : "mm";
    auto it = c.find(key);
    if (it == c.end() || it->is_null()) {
        buf.clear();
    } else if (game == ComboRando::GAME_MM && view != ComboSectionView::kWhole) {
        buf = ComboMmSectionForLiveWrite(*it, view == ComboSectionView::kMmLiveWriteWithOwlBlob).dump();
    } else {
        buf = it->dump();
    }
    tl_containerIoStats.sectionDumpMs = timer.Lap();
    tl_containerIoStats.sectionBytes = buf.size();
    if (FnShelfSet set = game == ComboRando::GAME_OOT ? SOH_BottleShelfSetState : MM_BottleShelfSetState) {
        set(ComboObjectOf(c)
                .value("bottleShelf", nlohmann::json::object())
                .value(key, nlohmann::json::object())
                .dump()
                .c_str());
    }
    if (FnShelfSet set = game == ComboRando::GAME_OOT ? SOH_ComboHealthSetState : MM_ComboHealthSetState) {
        // The shared health / magic in the container is only as new as the last save WRITE; the running game's own
        // state is newer (a fairy's refill, a spell, damage since). Any save READ mid-play -- and MM reads its save
        // during play -- used to push that stale copy back into the game: a Great Fairy refill in Termina snapped
        // back to the old amount ten frames later and crossed into Hyrule that way (owner 2026-11-15: "magic desync
        // is still broken between termina and hyrule"; reproduced on the owner's save). Now the live state wins: the
        // container is refreshed from it, the game being played keeps its own, and only another game (dormant or
        // arriving) takes the shared state, from that fresh copy.
        // That holds only for the slot the live state came from: the file select reads every slot, and a state kept
        // for, or stored into, another slot gave that file the other one's hearts (#30). A read of any other slot
        // hands the reader that slot's own combo.health (ComboHealth::ApplySaveRead).
        FnShelfGet liveGet =
            (g_comboHealthActiveGame == ComboRando::GAME_OOT) ? SOH_ComboHealthGetState : MM_ComboHealthGetState;
        nlohmann::json live = nlohmann::json::object();
        if (liveGet != nullptr) {
            live = nlohmann::json::parse(liveGet(), nullptr, false);
        }
        const bool liveValid = live.is_object() && (live.value("health", -1) >= 0);
        const bool kept = ComboHealth::ApplySaveRead(
            g_comboHealthSlots, g_comboHealthActiveGame, liveValid, game, fileNum, [&] { c["combo"]["health"] = live; },
            [&] {
                const std::string health = ComboObjectOf(c).value("health", nlohmann::json::object()).dump();
                ComboLog::Info() << "[ComboShip] save read for " << key << " (slot " << fileNum
                                 << "): shared health set " << health;
                set(health.c_str());
            });
        if (kept) {
            ComboLog::Info() << "[ComboShip] save read for " << key
                             << " (the game in play): its live shared state kept";
        }
    }
    return buf.c_str();
}

static const char* Combo_ReadGameSave(int game, int fileNum) {
    return Combo_ReadGameSaveAs(game, fileNum, ComboSectionView::kWhole);
}

// MM's live save reads through this one (MM_SetComboLiveWriteRead); everything but the section text is the same read.
static const char* Combo_ReadGameSaveForLiveWrite(int game, int fileNum, int keepOwlBlobFields) {
    return Combo_ReadGameSaveAs(game, fileNum,
                                (keepOwlBlobFields != 0) ? ComboSectionView::kMmLiveWriteWithOwlBlob
                                                         : ComboSectionView::kMmLiveWrite);
}

// Read-modify-write the FULL container (never re-derived) so the other game's section stays intact
// when e.g. an Anchor MM write lands during OOT play. Malformed inbound leaves the section untouched.
// Owner ruling 2026-11-12 (age kept across games): OOT's live save is the truth for Link's age and tunic (MM has no
// time travel). Pushed into MM before every MM boot/resume; mirrored into the container so a slot that comes up
// straight in MM, with no OOT save loaded, still remembers that Link is adult.
static int (*SOH_GetComboLinkState)(void) = nullptr;
static void (*MM_SetComboLinkState)(int, int) = nullptr;
// Shared button layout (owner ask 2026-11-12): game-neutral keys carried across every switch (ComboEquipShare.cpp).
static const char* (*SOH_GetComboButtons)(void) = nullptr;
static void (*SOH_SetComboButtons)(const char*) = nullptr;
static const char* (*MM_GetComboButtons)(void) = nullptr;
static void (*MM_SetComboButtons)(const char*) = nullptr;

static void (*MM_SetComboForm)(int) = nullptr;
static int (*SOH_GetComboMask)(void) = nullptr; // the worn mask across the doors (-1 none / OOT item / 0x100|MM item)
static void (*SOH_SetComboMask)(int) = nullptr;
static int (*MM_GetComboMask)(void) = nullptr;
static void (*MM_SetComboMask)(int) = nullptr;
static int (*MM_GetComboForm)(void) = nullptr;
static void (*SOH_SetComboForm)(int) = nullptr;
// Handoff values (ComboAdultBody.cpp, OTRGlobals.cpp, soh ComboForms.h).
constexpr int kComboNoPendingForm = -1;
constexpr int kComboNoPendingMask = -2;
constexpr int kComboNoMask = -1;

// carryForm: Link crossed a door, so his form goes with him. A save loaded from file select keeps the form MM saved.
static void Combo_PushLinkStateToMM(int fileNum, bool carryForm) {
    if (!MM_SetComboLinkState)
        return;
    int st = SOH_GetComboLinkState ? SOH_GetComboLinkState() : -1;
    if (ComboIsValidSlot(fileNum)) {
        std::lock_guard<std::mutex> lk(g_containerMutex);
        auto& c = LoadOrCreateContainer(fileNum);
        if (st >= 0) {
            c["combo"]["link"] = { { "adult", (st & 1) != 0 }, { "tunic", (st >> 1) & 3 }, { "form", (st >> 3) & 7 } };
            FlushContainer(fileNum);
        } else {
            const nlohmann::json link =
                c.value("combo", nlohmann::json::object()).value("link", nlohmann::json::object());
            st = (link.value("adult", false) ? 1 : 0) | (link.value("tunic", 0) << 1) | (link.value("form", 0) << 3);
        }
    }
    if (st < 0)
        st = 0;
    ComboLog::Info() << "[ComboShip] Link enters Termina as " << ((st & 1) ? "ADULT" : "child")
                     << (carryForm ? std::array<const char*, 8>{ "", " (Goron)", " (Zora)", " (Deku)",
                                                                 " (Fierce Deity)", "", "", "" }[(st >> 3) & 7]
                                   : " (form from MM's save)")
                     << "\n";
    MM_SetComboLinkState(st & 1, (st >> 1) & 3);
    if (MM_SetComboForm)
        MM_SetComboForm(carryForm ? ((st >> 3) & 7) : kComboNoPendingForm);
}

// One health / magic bar for both games (combo/ComboSharedHealth.h): at every switch the game Link leaves hands its
// live shared state straight to the game he enters, and into the slot's container (MM's first boot reads it from
// there). Before this the state only travelled inside a save write: OOT resumed with what it had when Link left, so a
// Great Fairy's refill in Termina (or damage taken there) was forgotten back in Hyrule (owner 2026-11-14).
static int sHandoffSlot = -1; // the slot Link took into Termina (g_PendingMMFileNum is cleared before OOT resumes)
static void Combo_HandoffSharedHealth(int fromGame, int toGame, int fileNum) {
    if (toGame == ComboRando::GAME_MM) {
        sHandoffSlot = fileNum;
    } else if (!ComboIsValidSlot(fileNum)) {
        fileNum = sHandoffSlot;
    }
    FnShelfGet get = (fromGame == ComboRando::GAME_OOT) ? SOH_ComboHealthGetState : MM_ComboHealthGetState;
    FnShelfSet set = (toGame == ComboRando::GAME_OOT) ? SOH_ComboHealthSetState : MM_ComboHealthSetState;
    if ((get == nullptr) || (set == nullptr)) {
        return;
    }
    const std::string state = get();
    if (state.empty() || (state == "{}")) {
        return;
    }
    set(state.c_str());
    {
        std::lock_guard<std::mutex> lk(g_containerMutex);
        g_comboHealthSlots.HandedOff(fromGame, toGame);
        // Stored only as the slot it came from (ComboSharedHealthSlots.h).
        if (ComboIsValidSlot(fileNum) && g_comboHealthSlots.Owns(toGame, fileNum)) {
            auto& c = LoadOrCreateContainer(fileNum);
            try {
                c["combo"]["health"] = nlohmann::json::parse(state);
                FlushContainer(fileNum);
            } catch (...) { ComboLog::Caught("storing the shared health of slot " + std::to_string(fileNum)); }
        }
    }
    ComboLog::Info() << "[ComboShip] shared health/magic handed " << (fromGame == ComboRando::GAME_OOT ? "OOT" : "MM")
                     << " -> " << (toGame == ComboRando::GAME_OOT ? "OOT" : "MM") << ": " << state;
}

static void Combo_WriteGameSave(int game, int fileNum, const char* json) {
    if (!json)
        return;
    // Same guard as the read: a sentinel fileNum must never create a phantom container. Say so once —
    // the session this fires in drops every save, and the load failure may be hours back in the log.
    if (!ComboIsValidSlot(fileNum)) {
        static bool warned = false;
        if (!warned) {
            warned = true;
            ComboLog::Warn() << "[ComboShip] dropping save write for game " << game << ": no slot loaded (fileNum "
                             << fileNum << ")";
        }
        return;
    }
    tl_containerIoStats = {};
    ComboSaveTiming::Stopwatch timer;
    std::lock_guard<std::mutex> lk(g_containerMutex);
    tl_containerIoStats.lockWaitMs = timer.Lap();
    auto& c = LoadOrCreateContainer(fileNum);
    const char* key = (game == ComboRando::GAME_OOT) ? "oot" : "mm";
    try {
        c[key] = nlohmann::json::parse(json);
        if (FnShelfGet get = game == ComboRando::GAME_OOT ? SOH_BottleShelfGetState : MM_BottleShelfGetState)
            c["combo"]["bottleShelf"][key] = nlohmann::json::parse(get());
        // Only the state taken from this slot: a new file's first write would otherwise store the last slot read's.
        if ((game == g_foregroundGame) && g_comboHealthSlots.Owns(game, fileNum)) {
            if (FnShelfGet get = game == ComboRando::GAME_OOT ? SOH_ComboHealthGetState : MM_ComboHealthGetState)
                c["combo"]["health"] = nlohmann::json::parse(get());
        }
    } catch (...) {
        ComboLog::Caught(std::string("writing the ") + key + " save of slot " + std::to_string(fileNum) +
                         ": the write is dropped");
        return;
    }
    tl_containerIoStats.parseMs = timer.Lap();
    tl_containerIoStats.sectionBytes = std::strlen(json);
    FlushContainer(fileNum);
    if (timer.TotalMs() >= ComboSaveTiming::kSlowWriteMs)
        ComboSaveTiming::SampleKernelWriteback(tl_containerIoStats);
}

// Record which game the player is now in, so a quit-and-reload resumes there. Set at the two
// transitions only — NOT from save writes: loading an OOT save itself writes sections (rando and
// check-tracker OnLoadGame handlers), which would stamp OOT over the MM the player actually left in.
static void Combo_SetLastGame(int fileNum, int game) {
    std::lock_guard<std::mutex> lk(g_containerMutex);
    auto& c = LoadOrCreateContainer(fileNum);
    if (c.value("combo", nlohmann::json::object()).value("lastGame", -1) == game)
        return; // already correct — don't rewrite the container for nothing
    ComboLog::Info() << "[ComboShip] lastGame <- " << game << " (slot " << fileNum << ")";
    c["combo"]["lastGame"] = game;
    FlushContainer(fileNum);
}

// Which game a slot was last saved in (GameId). Absent => OOT, so pre-lastGame saves resume as before.
static int Combo_GetLastGame(int fileNum) {
    std::lock_guard<std::mutex> lk(g_containerMutex);
    auto& c = LoadOrCreateContainer(fileNum);
    int g = c.value("combo", nlohmann::json::object()).value("lastGame", (int)ComboRando::GAME_OOT);
    return (g == ComboRando::GAME_MM) ? ComboRando::GAME_MM : ComboRando::GAME_OOT;
}

// The slot's mode (combo/rando/ComboMode.h), combo.mode in its container. Absent = a combo randomizer slot.
static ComboRando::ComboMode Combo_GetSlotMode(int fileNum) {
    if (!ComboIsValidSlot(fileNum))
        return ComboRando::ComboMode{};
    std::lock_guard<std::mutex> lk(g_containerMutex);
    auto& c = LoadOrCreateContainer(fileNum);
    auto combo = c.find("combo");
    if (combo == c.end() || !combo->is_object())
        return ComboRando::ComboMode{};
    auto mode = combo->find(ComboRando::kComboModeKey);
    return mode == combo->end() ? ComboRando::ComboMode{} : ComboRando::ComboMode::FromJson(*mode);
}

static void Combo_SetSlotMode(int fileNum, const ComboRando::ComboMode& mode) {
    if (!ComboIsValidSlot(fileNum))
        return;
    std::lock_guard<std::mutex> lk(g_containerMutex);
    auto& c = LoadOrCreateContainer(fileNum);
    c["combo"][ComboRando::kComboModeKey] = mode.ToJson();
    FlushContainer(fileNum);
}

// ComboShip (#165): the slot's cross-game personal notes. One note per slot, editable from either
// game. Returned in a thread_local buffer (same lifetime contract as Combo_ReadGameSave).
static const char* Combo_GetNotes(int fileNum) {
    thread_local std::string buf;
    if (!ComboIsValidSlot(fileNum)) {
        buf.clear();
        return buf.c_str();
    }
    std::lock_guard<std::mutex> lk(g_containerMutex);
    buf.clear();
    // find()-based: never throws (comboui calls these by raw fn-ptr) and never copies combo.rando.
    auto& c = LoadOrCreateContainer(fileNum);
    auto combo = c.find("combo");
    if (combo != c.end() && combo->is_object()) {
        auto n = combo->find("notes");
        if (n != combo->end() && n->is_string())
            buf = n->get<std::string>();
    }
    return buf.c_str();
}

static void Combo_SetNotes(int fileNum, const char* text) {
    if (!text || !ComboIsValidSlot(fileNum))
        return;
    std::lock_guard<std::mutex> lk(g_containerMutex);
    auto& c = LoadOrCreateContainer(fileNum);
    const std::string* cur = nullptr;
    auto combo = c.find("combo");
    if (combo != c.end() && combo->is_object()) {
        auto n = combo->find("notes");
        if (n != combo->end() && n->is_string())
            cur = &n->get_ref<const std::string&>();
    }
    // Unchanged — don't rewrite the container on every debounce (absent/non-string compares as "").
    if (cur ? *cur == text : !*text)
        return;
    c["combo"]["notes"] = text;
    FlushContainer(fileNum);
}

// ComboShip (issue #1): erasing a slot from either game's file-select wipes BOTH saves — each game
// fires its Set*-registered callback with the slot, the launcher routes it to the other game's
// save-only delete export (never re-entering a menu erase path). See docs/deviations/boot-shutdown.md.
typedef void (*FnSetDeleteForeignSave)(void (*)(int));
typedef void (*FnDeleteSaveFile)(int);
static FnSetDeleteForeignSave SOH_SetDeleteForeignSave = nullptr;
static FnSetDeleteForeignSave MM_SetDeleteForeignSave = nullptr;
static FnDeleteSaveFile SOH_DeleteSaveFile = nullptr;
static FnDeleteSaveFile MM_DeleteSaveFile = nullptr;

// Registered into each game; invoked when that game erases a slot. Routes the (0-based) slot to the
// OTHER game's delete export, then removes the merged container. The launcher does no index math —
// MM's 1-based JSON naming is handled inside MM_DeleteSaveFile.
static void DeleteForeignSaveFromOOT(int slot) {
    if (MM_DeleteSaveFile)
        MM_DeleteSaveFile(slot);
    EraseComboContainer(slot); // remove the slot's merged container (baked rando + both saves)
}
static void DeleteForeignSaveFromMM(int slot) {
    if (SOH_DeleteSaveFile)
        SOH_DeleteSaveFile(slot);
    EraseComboContainer(slot);
}

// ComboShip: placement injection exports
typedef void (*FnSetGenerateCb)(void (*)(int));
typedef void (*FnApplyPlacements)(const char*);
// Returns 0 on success; nonzero means the placement apply failed and the slot has no MM placements.
typedef int (*FnMMInitRandoSave)(int, const char*, const unsigned char*);
typedef void (*FnMMInitVanillaSave)(int, const unsigned char*);
typedef void (*FnSetSlotModeLabelCb)(const char* (*)(int));
typedef void (*FnSetComboRandoSeed)(uint64_t);
typedef void (*FnSetComboSeedHash)(uint32_t);
static FnSetGenerateCb SOH_SetOnComboGenerateCallback = nullptr;
static FnApplyPlacements SOH_ApplyRandoPlacements = nullptr;
static FnMMInitRandoSave MM_InitRandoSaveFile = nullptr;
static FnMMInitVanillaSave MM_InitVanillaSaveFile = nullptr;
static FnSetSlotModeLabelCb SOH_SetSlotModeLabelCallback = nullptr;
static void (*MM_SetComboVanillaSlot)(int vanilla) = nullptr;
static FnSetComboRandoSeed SOH_SetComboRandoSeed = nullptr;
static FnSetComboRandoSeed MM_SetComboRandoSeed = nullptr;
static FnSetComboSeedHash SOH_SetComboSeedHash = nullptr;

// ComboShip: window-driven generate request (threaded, progress-reporting)
typedef void (*FnSetGenReqCb)(void (*)(const char*));
typedef void (*FnSetSeedGenerated)(uint8_t);
typedef void (*FnSetComboProgressPtr)(const ComboRando::ComboGenProgress*);
typedef void (*FnSetComboFinalizeCb)(int (*)());
static FnSetGenReqCb SOH_SetOnComboGenerateRequestCallback = nullptr;
static FnSetSeedGenerated SOH_SetSeedGenerated = nullptr;
static FnSetComboProgressPtr SOH_SetComboProgressPtr = nullptr;
static FnSetComboFinalizeCb SOH_SetOnComboFinalizeCallback = nullptr;

static std::atomic<bool> g_GenerateBusy{ false };

// ComboShip: non-blocking generation. The heavy fill runs on g_GenerateThread; the main thread
// keeps rendering + playing music + showing progress, and runs the gSaveContext-mutating apply
// itself via Combo_PollFinalize (see the file-select poll). g_ComboProgress is the single source
// of truth, shared read-only with soh.dll via SOH_SetComboProgressPtr.
static std::thread g_GenerateThread;
static ComboRando::ComboGenProgress g_ComboProgress;
static std::atomic<bool> g_ComboPendingFinalize{ false }; // worker succeeded, main-thread apply not yet run
// Main-thread finalize inputs stashed by the worker (consumed by Combo_FinalizeGenerate).
static std::string g_FinalizeOotApply;
static std::filesystem::path g_FinalizeSpoilerPath;
static uint32_t g_FinalizeDisplaySeed = 0;
static uint32_t g_FinalizeMasterSeed = 0; // #169: the gen-roll latch keys off the master seed, not the display hash
// Consolidated spoiler JSON for the just-generated seed. The worker writes the pending file from it;
// Combo_OnOOTSaveInit bakes it into the slot's container and pushes it into both DLLs at Start.
static std::string g_ConsolidatedJson;

// ---------- ComboShip-owned Anchor connection (Phase 1) ----------
// The persistent socket + receive thread live HERE (launcher) so the connection survives OOT<->MM
// transitions. soh's Anchor keeps its packet/handler/menu logic but redirects transport through the
// callbacks registered below and receives inbound via SOH_Anchor_RecvJson. See docs/deviations/anchor.md.
typedef void (*FnSetAnchorSend)(void (*)(const char*));
typedef void (*FnSetAnchorConnect)(void (*)(const char*, uint16_t));
typedef void (*FnSetAnchorDisconnect)(void (*)(void));
typedef void (*FnAnchorRecv)(const char*);
static FnSetAnchorSend SOH_SetAnchorSend = nullptr;
static FnSetAnchorConnect SOH_SetAnchorConnect = nullptr;
static FnSetAnchorDisconnect SOH_SetAnchorDisconnect = nullptr;
static FnAnchorRecv SOH_Anchor_RecvJson = nullptr;
static FnVoidArgless SOH_Anchor_OnConnected = nullptr;
static FnVoidArgless SOH_Anchor_OnDisconnected = nullptr;
// Bug 2: launcher-orchestrated resync, dormant-safe (see ComboAnchor::RequestFullResync below).
static FnVoidArgless SOH_Anchor_RequestResync = nullptr;

// MM Anchor adapter exports (Phase 2). MM piggybacks on the same launcher-owned connection; it is
// activated/deactivated on transitions and receives inbound packets when it is the active game.
static FnSetAnchorSend MM_SetAnchorSend = nullptr;
static FnAnchorRecv MM_Anchor_RecvJson = nullptr;
static FnVoidArgless MM_Anchor_Activate = nullptr;
static FnVoidArgless MM_Anchor_Deactivate = nullptr;
static FnVoidArgless MM_Anchor_RequestResync = nullptr;

// A6: live dormant-game co-op sync. The launcher feeds every inbound packet to BOTH games; the active
// game calls the registered pump each frame so the dormant sibling applies save-affecting packets on
// the game thread (never the receive thread — that would race the active game's save writes).
typedef void (*FnSetPumpDormant)(void (*)());
static FnSetPumpDormant SOH_SetPumpDormant = nullptr;
static FnSetPumpDormant MM_SetPumpDormant = nullptr;
static FnVoidArgless SOH_Anchor_PumpDormant = nullptr;
static FnVoidArgless MM_Anchor_PumpDormant = nullptr;
static FnVoidArgless SOH_Anchor_DiscardDormant = nullptr;
static FnVoidArgless MM_Anchor_DiscardDormant = nullptr;

// Co-op hardening (2026-11-13): thread-safe toast into a game's notification window (prefix, message,
// suffix, gate CVar or null = always). The game queues it and shows it on its next UI frame, so this is
// safe to call from the Anchor receive thread. Only the foreground game's window is drawn.
typedef void (*FnComboToast)(const char*, const char*, const char*, const char*);
static FnComboToast SOH_ComboToast = nullptr;
static FnComboToast MM_ComboToast = nullptr;
// Co-op hardening (2026-11-13): TCP keepalive on the Anchor socket (combo/ComboNetKeepAlive.cpp).
bool ComboNet_EnableKeepAlive(void* sdlTcpSocket);

// Cross-game item delivery seam (issue #3). Each game's foreign-check detection (and the Anchor
// receive path) routes an item to the OTHER game through one launcher-owned dispatcher, which calls
// the target DLL's save-only grant export. The same dispatcher serves the single-player and
// networked paths. targetGame/srcGame use the GameId convention 0 = OOT, 1 = MM (== sActiveGame).
typedef void (*FnSetCrossRoute)(void (*)(int, const char*));
// Deliver callback carries srcCheckName too (bug 3: keys the launcher-side receive dedup below).
typedef void (*FnSetCrossDeliver)(void (*)(int, const char*, const char*));
typedef void (*FnGrantCrossItem)(const char*);
static FnSetCrossDeliver SOH_SetCrossDeliver = nullptr;
static FnSetCrossDeliver MM_SetCrossDeliver = nullptr;
static FnGrantCrossItem SOH_GrantCrossItem = nullptr;
static FnGrantCrossItem MM_GrantCrossItem = nullptr;
static FnSetCrossRoute SOH_SetMarkForeignObtained = nullptr;
static FnSetCrossRoute MM_SetMarkForeignObtained = nullptr;
static FnGrantCrossItem SOH_MarkForeignObtained = nullptr;
static FnGrantCrossItem MM_MarkForeignObtained = nullptr;

// ComboShip: gate the ending on BOTH final bosses. Each game calls the registered callback when its
// final boss dies (OOT Ganon / MM Majora): it records the kill in the per-slot completion sidecar and
// returns 1 iff both are now dead. The game then plays its native ending (finale) or warps the player
// back to the cross-game portal to finish the other game. See docs/UPSTREAM_MERGES.md.
typedef void (*FnSetBossDefeatedCb)(int (*)(int, int));
static FnSetBossDefeatedCb SOH_SetFinalBossDefeatedCb = nullptr;
static FnSetBossDefeatedCb MM_SetFinalBossDefeatedCb = nullptr;
static bool g_comboCompletion[2] = { false, false };
static int g_comboCompletionSlot = -1;
// "Release checks on boss kill" (combo/ComboRelease.h): each game's giver, and the setting (the CVar store is one
// instance across the exe and both DLLs, so soh answers for both games). Which games' checks the loaded slot already
// released lives in the container (combo.released); a kill queues a release, and the per-frame tick runs it.
typedef int (*FnReleaseChecks)(void);
static FnReleaseChecks SOH_ReleaseRemainingChecks = nullptr;
static FnReleaseChecks MM_ReleaseRemainingChecks = nullptr;
// The collecting half: each game's checks holding the other game's items (argument: the slot).
typedef int (*FnReleaseForeignChecks)(int);
static FnReleaseForeignChecks SOH_ReleaseForeignChecks = nullptr;
static FnReleaseForeignChecks MM_ReleaseForeignChecks = nullptr;
// Every remaining check of a game, with no notification of its own, whichever game is played (argument: the slot): the
// "both bosses" release.
static FnReleaseForeignChecks SOH_ReleaseAllRemainingChecks = nullptr;
static FnReleaseForeignChecks MM_ReleaseAllRemainingChecks = nullptr;
// Catching an Archipelago file up with the server: the named checks (a JSON array of the game's own check names) are
// marked obtained and their items given. Returns how many it marked and, in the last argument, how many items it
// gave; ComboRelease::kCannotRelease when the game holds no rando save for the slot.
typedef int (*FnReleaseNamedChecks)(const char* namesJson, int fileNum, int* itemsGiven);
static FnReleaseNamedChecks SOH_ReleaseNamedChecks = nullptr;
static FnReleaseNamedChecks MM_ReleaseNamedChecks = nullptr;
static int (*SOH_ComboReleaseOnBossKillMode)(void) = nullptr; // ComboRelease::Mode
static bool g_comboReleased[2] = { false, false };
static std::atomic<bool> g_releasePending[2] = {};
static std::atomic<bool> g_releaseBothPending{ false }; // both bosses are beaten: release both games
// A released game whose collecting half (Combo_CollectReleasedGame) is still to run for the loaded slot: set by the
// release, and at slot load for a game released before (by a build without the collecting half, or with the other
// game's save absent). Repeating it is cheap: the collector finds nothing left.
static std::atomic<bool> g_collectPending[2] = {};
// Co-op hardening (2026-11-13): masterSeed of the loaded slot (0 = none / pre-masterSeed container).
// Scopes the Anchor offline outbox, so a held packet is never replayed into a different playthrough.
// Written on the game thread (LoadComboCompletion), read on the Anchor thread.
static std::atomic<uint32_t> g_loadedMasterSeed{ 0 };

// ComboShip (#136): Triforce Hunt is ONE combined goal — the launcher pushes it into both DLLs, sums
// both counters on every piece grant/merge, and dispatches the ending itself.
typedef void (*FnSetComboGoal)(int hunt, int required, int pieces);
typedef int (*FnReadComboGoalCVars)(int* required, int* total);
typedef int (*FnGetTriforceCount)(void);
typedef void (*FnTriggerTriforceCredits)(int dormant);
typedef void (*FnSetTriforceProgressCb)(void (*)(int, int));
typedef void (*FnSetOtherTriforceCountCb)(int (*)(void));
static FnSetComboGoal SOH_SetComboGoal = nullptr;
static FnSetComboGoal MM_SetComboGoal = nullptr;
static FnReadComboGoalCVars SOH_ReadComboGoalCVars = nullptr;
static FnGetTriforceCount SOH_GetTriforcePieceCount = nullptr;
static FnGetTriforceCount MM_GetTriforcePieceCount = nullptr;
static FnTriggerTriforceCredits SOH_TriggerTriforceCredits = nullptr;
static FnTriggerTriforceCredits MM_TriggerTriforceCredits = nullptr;
static FnSetTriforceProgressCb SOH_SetTriforceProgressCb = nullptr;
static FnSetTriforceProgressCb MM_SetTriforceProgressCb = nullptr;
static FnSetOtherTriforceCountCb SOH_SetOtherTriforceCountCb = nullptr;
static FnSetOtherTriforceCountCb MM_SetOtherTriforceCountCb = nullptr;
// Active goal for the loaded slot (0 required = the both-bosses goal) + the one-shot completion latch.
static bool g_goalHunt = false;
static int g_goalRequired = 0;
static int g_goalTotal = -1; // combined pieces the seed places; -1 = seed predates the combo-owned total
static bool g_comboTriforceDone = false;

// ComboShip (#135): starting game. The menu CVar may say Random; the launcher resolves it per seed and
// pushes the concrete value, which soh's FinalizeSettings turns into forced age/forest/exclusions.
typedef void (*FnSetComboStartingGame)(int mmStart);
typedef int (*FnReadComboStartingGameCVar)(void);
static FnSetComboStartingGame SOH_SetComboStartingGame = nullptr;
static FnReadComboStartingGameCVar SOH_ReadComboStartingGameCVar = nullptr;
// Starting game of the LOADED slot (seed-bound, like g_goalHunt).
static bool g_startingGameMM = false;

// Games (combo/rando/ComboGames.h): Combo, OoT only or MM only. Read from soh.dll's CVar at generation, seed-bound
// after (spoiler "games"), pushed to both DLLs, which keep a solo seed from crossing between the games.
typedef int (*FnReadComboGamesCVar)(void);
typedef void (*FnSetComboGames)(int games);
static FnReadComboGamesCVar SOH_ReadComboGamesCVar = nullptr;
static FnSetComboGames SOH_SetComboGames = nullptr;
static FnSetComboGames MM_SetComboGames = nullptr;
// Games of the LOADED slot.
static ComboRando::ComboGames g_comboGames = ComboRando::COMBO_GAMES_BOTH;
// Mode of the LOADED slot (combo/rando/ComboMode.h). A vanilla slot has no seed: g_comboGames is its game, so every
// one-game refusal above applies to it as to a one-game seed.
static ComboRando::ComboMode g_activeMode;
static void PushComboGames(ComboRando::ComboGames games) {
    if (SOH_SetComboGames)
        SOH_SetComboGames(static_cast<int>(games));
    if (MM_SetComboGames)
        MM_SetComboGames(static_cast<int>(games));
}
// The run is complete: both final bosses, or the played game's in a solo seed.
// The games the loaded slot's seed plays.
static const bool* Combo_GamesInSeed() {
    static bool inSeed[2];
    inSeed[0] = g_comboGames != ComboRando::COMBO_GAMES_MM;
    inSeed[1] = g_comboGames != ComboRando::COMBO_GAMES_OOT;
    return inSeed;
}
static bool ComboBossesComplete(const bool completion[2]) {
    if (g_comboGames == ComboRando::COMBO_GAMES_OOT)
        return completion[0];
    if (g_comboGames == ComboRando::COMBO_GAMES_MM)
        return completion[1];
    return completion[0] && completion[1];
}
// The ways between the games that the loaded slot's mode and final-boss record leave open.
static int Combo_CrossGateMask() {
    return ComboRando::CrossGate::Mask(g_activeMode, g_comboCompletion[0], g_comboCompletion[1]);
}

// Shared Items (OoTMM-style, combo/rando/SharedItems.h). SOH_SetComboSharedItems is OOT-only — it
// shapes OOT's gen-time wallet force (settings.cpp); nothing on the MM side depends on the mask.
typedef void (*FnSetComboSharedItems)(uint32_t mask);
typedef uint32_t (*FnReadComboSharedCVars)(void);
typedef int (*FnGetSharedTier)(int family);
typedef void (*FnRaiseSharedTier)(int family, int tier);
typedef void (*FnSetSharedChangedCb)(void (*)(int, int));
typedef void (*FnSetSharedTickCb)(void (*)(void));
static FnSetComboSharedItems SOH_SetComboSharedItems = nullptr;
// MM's mirror of the OOT setter — mask-gated vendor pokes (e.g. Bombchu Bag family) read it.
static FnSetComboSharedItems MM_SetComboSharedItems = nullptr;
static FnReadComboSharedCVars SOH_ReadComboSharedCVars = nullptr;
static FnGetSharedTier SOH_GetSharedTier = nullptr;
static FnGetSharedTier MM_GetSharedTier = nullptr;
static FnRaiseSharedTier SOH_RaiseSharedTier = nullptr;
static FnRaiseSharedTier MM_RaiseSharedTier = nullptr;
static FnSetSharedChangedCb SOH_SetSharedChangedCb = nullptr;
static FnSetSharedChangedCb MM_SetSharedChangedCb = nullptr;
static FnSetSharedTickCb SOH_SetSharedTickCb = nullptr;
static FnSetSharedTickCb MM_SetSharedTickCb = nullptr;
// Optional: between Begin and End a game's reconcile saves only mark a save as owed, and End writes it once.
typedef void (*FnSaveBatch)(void);
static FnSaveBatch SOH_ComboSaveBatchBegin = nullptr;
static FnSaveBatch SOH_ComboSaveBatchEnd = nullptr;
static FnSaveBatch MM_ComboSaveBatchBegin = nullptr;
static FnSaveBatch MM_ComboSaveBatchEnd = nullptr;
// Holds a game's save batch open for the life of the guard; inert when the game exports none.
struct SaveBatchGuard {
    FnSaveBatch end;
    SaveBatchGuard(FnSaveBatch begin, FnSaveBatch endFn) : end((begin != nullptr) ? endFn : nullptr) {
        if (end != nullptr)
            begin();
    }
    ~SaveBatchGuard() {
        if (end != nullptr)
            end();
    }
};
// Shared-items mask of the LOADED slot (seed-bound, like g_goalHunt/g_startingGameMM). Absent key = 0.
static uint32_t g_sharedMask = 0;
static bool g_unifiedInventory = false; // owner ruling 2026-11-11: the loaded slot's seed shares every item
typedef void (*FnSetInt)(int);
static FnSetInt SOH_SetComboUnifiedInventory = nullptr;
static FnSetInt SOH_SetComboFormLogicCredit = nullptr;
static void Combo_PushFormLogicCredit(bool on) {
    if (SOH_SetComboFormLogicCredit)
        SOH_SetComboFormLogicCredit(on ? 1 : 0);
}
// The Lost Woods link of the seed in play or being generated, pushed to both DLLs (logic and the walk itself).
static FnSetInt SOH_SetComboLostWoodsLink = nullptr;
static FnSetInt MM_SetComboLostWoodsLink = nullptr;
static bool g_lostWoodsLink = false; // of the LOADED slot
static void Combo_PushLostWoodsLink(bool on) {
    if (SOH_SetComboLostWoodsLink)
        SOH_SetComboLostWoodsLink(on ? 1 : 0);
    if (MM_SetComboLostWoodsLink)
        MM_SetComboLostWoodsLink(on ? 1 : 0);
}
// Which ways between the games are open in the LOADED slot (combo/rando/ComboCrossGate.h), pushed to both DLLs.
static FnSetInt SOH_SetComboCrossGate = nullptr;
static FnSetInt MM_SetComboCrossGate = nullptr;
static void Combo_PushCrossGate(int mask) {
    if (SOH_SetComboCrossGate)
        SOH_SetComboCrossGate(mask);
    if (MM_SetComboCrossGate)
        MM_SetComboCrossGate(mask);
}
// The Back to back page's "This file" view reads and edits the loaded slot's choices through these (registered with
// ComboUI_SetBackToBackStore). Only the editable choices change (BackToBack::ApplyEditedOptions); the slot's mode is
// saved with the file and the new options are pushed to both DLLs at once.
typedef int (*FnGetFileOptions)(ComboRando::BackToBack::OptionBits*);
typedef void (*FnComboUISetBackToBackStore)(FnGetFileOptions, FnSetOptions);
static FnComboUISetBackToBackStore ComboUI_SetBackToBackStore = nullptr;
// The loaded slot's Back to back page choices (ComboBackToBackSettings.h), pushed to both DLLs. 0 for every other slot.
static FnSetOptions SOH_SetComboBackToBackOptions = nullptr;
static FnSetOptions MM_SetComboBackToBackOptions = nullptr;
static void Combo_PushBackToBackOptions(ComboRando::BackToBack::OptionBits options) {
    if (SOH_SetComboBackToBackOptions)
        SOH_SetComboBackToBackOptions(options);
    if (MM_SetComboBackToBackOptions)
        MM_SetComboBackToBackOptions(options);
}
// The file select can copy another file over the loaded slot, or erase it, without a load: the slot's stored mode, not
// g_activeMode, says what the slot holds now.
static int Combo_GetLoadedBackToBackOptions(ComboRando::BackToBack::OptionBits* options) {
    if (!g_activeMode.IsBackToBack() || !ComboIsValidSlot(g_comboCompletionSlot))
        return 0;
    const ComboRando::ComboMode stored = Combo_GetSlotMode(g_comboCompletionSlot);
    if (!stored.IsBackToBack())
        return 0;
    *options = stored.options;
    return 1;
}
static void Combo_EditLoadedBackToBackOptions(ComboRando::BackToBack::OptionBits requested) {
    if (!g_activeMode.IsBackToBack() || !ComboIsValidSlot(g_comboCompletionSlot))
        return;
    ComboRando::ComboMode mode = Combo_GetSlotMode(g_comboCompletionSlot);
    if (!mode.IsBackToBack())
        return;
    mode.options = ComboRando::BackToBack::ApplyEditedOptions(mode.options, requested);
    Combo_SetSlotMode(g_comboCompletionSlot, mode);
    g_activeMode = mode;
    Combo_PushBackToBackOptions(mode.options);
}
// Seed-bound Master Quest dungeon set (ComboRando::kMasterQuestKey). SOH_SetComboRandoSeed unpins, so a push
// follows it; a seed without the key pushes nothing and OOT's FinalizeSettings rolls as it always did.
static FnDumpData SOH_DumpComboMasterQuestDungeons = nullptr;
static FnTakeStr SOH_SetComboMasterQuestDungeons = nullptr;
static nlohmann::json Combo_DumpMasterQuestDungeons() {
    if (!SOH_DumpComboMasterQuestDungeons)
        return nullptr;
    return ComboRando::MasterQuestFromDump(SOH_DumpComboMasterQuestDungeons());
}
static void Combo_PushMasterQuestDungeons(const nlohmann::json& seed) {
    const std::string stored = ComboRando::StoredMasterQuestText(seed);
    if (SOH_SetComboMasterQuestDungeons && !stored.empty())
        SOH_SetComboMasterQuestDungeons(stored.c_str());
}
static void (*SOH_SetComboMirrorStart)(uint32_t) = nullptr;
// Owner ruling 2026-11-12: under Unified Inventory OOT starts with what MM starts with. The mask comes from the MM
// settings in force (the live menu at generation, the seed's own `mm.settings` on reload), before OOT finalizes.
static void Combo_PushMirrorStart(bool unified, const std::string& mmSettingsJson) {
    if (!SOH_SetComboMirrorStart)
        return;
    uint32_t mask = 0;
    if (unified) {
        try {
            mask = ComboRando::MirrorStartMaskFromMmSettings(nlohmann::json::parse(mmSettingsJson));
        } catch (...) { ComboLog::Caught("reading the MM settings for the mirrored start"); }
    }
    SOH_SetComboMirrorStart(mask);
}
static bool g_sharedReconcilePending = false;
static bool g_sharedReconcileRunning = false;

// ComboShip (teleport songs): OOT's Song of Soaring reads MM's owl-statue flags and arrival entrances.
typedef int (*FnGetOwlFlags)(void);
typedef int (*FnGetOwlWarpEntrance)(int owlId);
typedef void (*FnSetOwlFlagsProvider)(int (*)(void));
typedef void (*FnSetOwlWarpEntranceProvider)(int (*)(int));
static FnGetOwlFlags MM_GetOwlActivationFlags = nullptr;
static FnGetOwlWarpEntrance MM_GetOwlWarpEntrance = nullptr;
static FnSetOwlFlagsProvider SOH_SetOwlFlagsProvider = nullptr;
static FnSetOwlWarpEntranceProvider SOH_SetOwlWarpEntranceProvider = nullptr;

// Discord Rich Presence (combo/discord/). Each game answers with its half of the state; the settings come from comboui,
// which owns the CVars. SetActiveGame sets the flag, so the next tick takes a snapshot at once.
static ComboDiscordGetStateFn SOH_DiscordGetState = nullptr;
static ComboDiscordGetStateFn MM_DiscordGetState = nullptr;
typedef uint32_t (*FnComboUIDiscordSettings)(void);
static FnComboUIDiscordSettings ComboUI_GetDiscordSettings = nullptr;
static std::atomic<bool> g_discordSnapshotDue{ true };

static bool Combo_ApFileLoaded(); // defined with the Archipelago client below: co-op is off in its files

namespace ComboAnchor {
static std::thread sThread;
static std::atomic<bool> sEnabled{ false };
static std::atomic<bool> sConnected{ false };
static std::string sHost;
static uint16_t sPort = 0;
static std::mutex sOutMutex;
static std::queue<std::string> sOutQueue;
// Which game inbound packets are dispatched to. 0 = OOT, 1 = MM. Updated by the game-switch loop
// via SetActiveGame on each transition. Phase 3 will route per-packet by TARGET game instead.
static std::atomic<int> sActiveGame{ 0 };
// Link state as the GAME thread must see it (co-op next, 2026-11-13). The receive thread never calls
// into a game's Anchor object any more: it only bumps this counter (odd = socket up, even = down), and
// the active game's per-frame pump (SyncLinkOnGameThread) applies the change. Connect/disconnect
// re-register ~45 GameInteractor hooks, send the HANDSHAKE and read gPlayState, none of which is safe
// next to a running game frame. One counter instead of a flag, so a drop + reconnect between two
// frames is still seen as "new connection, introduce yourself again". Written under sOutMutex.
static std::atomic<uint32_t> sLinkEpoch{ 0 };
// Guarded by sOutMutex. True once this connection's HANDSHAKE is in sOutQueue. The server drops every
// packet that arrives before the handshake, so until then nothing else may be queued (see Send()).
static bool sHandshakeQueued = false;

// ---- Co-op hardening (2026-11-13): offline outbox, link-state toasts, presence toasts ----
// Save-affecting packets that could not go out (disconnected, not introduced to the server yet, or a
// send failed mid-stream) are held here instead of being dropped, and flushed once the connection is
// usable again. Guarded by sOutMutex. Live-only packets (pose, sfx, presence) are dropped — replaying
// them is useless. The rules themselves (what is held, when an entry may go out, the disk format) are
// plain functions in combo/net/ComboAnchorOutbox.h so they can be tested without a socket.
namespace Core = ComboAnchorCore;
using Core::OutboxEntry;
static std::deque<OutboxEntry> sOutbox;
static std::atomic<int> sOutboxCount{ 0 };        // for the network panel, no lock needed
static std::atomic<bool> sEverConnected{ false }; // since Connect(): tells a reconnect from the first connect
static bool sOutboxDiskLoaded = false;            // disk outbox read once per process (guarded by sOutMutex)
static bool sOutboxDirty = false;                 // memory outbox newer than the disk copy (guarded by sOutMutex)
static bool sPresenceSeeded = false;              // guarded by sRosterMutex; first roster after connect only seeds
// Guarded by sOutMutex. "host:port/roomId" of the room this session last introduced itself to (taken
// from our own HANDSHAKE as it passes through Send()); empty until the first handshake after Connect().
// Stamped on every held packet, so a find held for one room is never delivered into another one.
static std::string sScope;
// Guarded by sOutMutex. When this connection's HANDSHAKE was queued (bounds the wait below).
static std::chrono::steady_clock::time_point sHandshakeAt;
// Our client id as the server confirmed it on THIS connection (self entry of ALL_CLIENT_STATE), 0 until
// then. Held packets are restamped with it before they go out: see Core::RestampClientId.
static std::atomic<uint32_t> sOwnIdThisConn{ 0 };
// The roster normally arrives right behind the handshake. If it never does, flush anyway after this
// long (unstamped) rather than holding progress back for the whole connection.
constexpr int kFlushOwnIdWaitSeconds = 10;

// ---- Co-op next block 2 (2026-11-14): delivery. Rules in combo/net/ComboAnchorDelivery.h. ----
// Ids of save-affecting packets this client has already handed to its games (live, or inside a
// team-state queue). A second copy is dropped. Own mutex: the receive thread inserts, the game thread
// clears it when a save slot is (re)loaded — from then on the games' state is the file's again, so
// "already applied" no longer holds and a replay must be let through.
static std::mutex sSeenMutex;
static Core::SeenIds sSeenIds;
// Receive thread only. Save-affecting packets written to the socket and not yet confirmed by an
// echoed marker; re-held when the connection dies (see ReceiveLoop).
static Core::InFlight sInFlight{ Core::kOutboxMaxEntries }; // as many as the outbox holds: a boss release is a burst
// True once a marker has come back from this server (since Connect()). Until then nothing is re-held:
// a relay that does not loop markers back would make every drop re-send the last kOutboxMaxEntries packets.
static std::atomic<bool> sMarkerProven{ false };
// Guarded by sOutMutex. Lets one REQUEST_TEAM_STATE out at a time (see the header for why).
static Core::TeamStateRequestGate sTeamReqGate;

static int64_t SteadyNowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// Unique per packet across processes and machines: a random per-process prefix plus a counter. Stamped
// once in Send(); a held packet keeps its id through the outbox, the disk and every re-send.
static std::string NextPacketId() {
    static const std::string sPrefix = [] {
        std::random_device rd;
        const uint64_t v = ((uint64_t)rd() << 32) ^ (uint64_t)rd() ^ ((uint64_t)std::time(nullptr) << 20);
        char buf[17];
        std::snprintf(buf, sizeof(buf), "%016llx", (unsigned long long)v);
        return std::string(buf);
    }();
    static std::atomic<uint64_t> sCounter{ 0 };
    return sPrefix + "-" + std::to_string(sCounter.fetch_add(1) + 1);
}

// Game thread: a save slot was (re)loaded.
static void ResetSeenPacketIds() {
    std::lock_guard<std::mutex> lk(sSeenMutex);
    sSeenIds.Clear();
}

// Game thread: a save slot was (re)loaded. What a slot without a seed held must not reach the next slot's room.
static void DropSeedlessOutbox() {
    std::lock_guard<std::mutex> lk(sOutMutex);
    if (Core::OutboxDropSeedless(sOutbox) == 0)
        return;
    sOutboxCount.store((int)sOutbox.size());
    sOutboxDirty = true;
}

static void Toast(const char* prefix, const char* message, const char* suffix, const char* gateCvar) {
    FnComboToast fn = sActiveGame.load() == 1 ? MM_ComboToast : SOH_ComboToast;
    if (fn)
        fn(prefix ? prefix : "", message ? message : "", suffix ? suffix : "", gateCvar);
}

// Hold sOutMutex. The only place sConnected changes, so sLinkEpoch's parity always matches it.
static void SetLinkLocked(bool up) {
    if (sConnected.exchange(up) != up)
        sLinkEpoch.fetch_add(1);
}

static std::filesystem::path OutboxPath() {
    return ComboRando::SaveDir() / "coop-outbox.json";
}

// Write the seed-scoped entries to disk (temp + rename, like the save container) if the memory outbox
// changed since the last write. Only the JSON text is built under sOutMutex; the file IO happens after
// the lock is released, so the game thread's Send() never waits for the disk. Callers: the receive
// thread, and Disconnect() after that thread was joined — never two at once, so writes stay in order.
static void PersistOutboxIfDirty() {
    std::string text; // empty = nothing persistable left: remove the file
    {
        std::lock_guard<std::mutex> lk(sOutMutex);
        if (!sOutboxDirty)
            return;
        sOutboxDirty = false;
        const nlohmann::json file = Core::OutboxToJson(sOutbox, COMBO_RELEASE_VERSION);
        if (!file["entries"].empty())
            text = file.dump();
    }
    std::error_code ec;
    const auto path = OutboxPath();
    if (text.empty()) {
        std::filesystem::remove(path, ec);
        return;
    }
    std::filesystem::create_directories(path.parent_path(), ec);
    auto tmp = path;
    tmp += ".temp";
    {
        std::ofstream out(tmp, std::ios::trunc | std::ios::binary);
        if (!out.is_open()) {
            ComboLog::Warn() << "[ComboShip][Anchor] cannot write " << path << " (held co-op items stay in memory)\n";
            return;
        }
        out << text;
    }
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::filesystem::remove(path, ec);
        std::filesystem::rename(tmp, path, ec);
    }
}

// Hold sOutMutex. Read packets a previous run held but never delivered (quit while offline).
static void LoadOutboxFromDiskLocked() {
    if (sOutboxDiskLoaded)
        return;
    sOutboxDiskLoaded = true;
    std::ifstream in(OutboxPath());
    if (!in.is_open())
        return;
    try {
        nlohmann::json j;
        in >> j;
        const size_t loaded = Core::OutboxFromJson(j, sOutbox, (int64_t)std::time(nullptr), COMBO_RELEASE_VERSION);
        ComboLog::Info() << "[ComboShip][Anchor] restored " << loaded << " held co-op packet(s) from disk";
    } catch (...) { ComboLog::Warn() << "[ComboShip][Anchor] ignoring unreadable co-op outbox file\n"; }
    sOutboxCount.store((int)sOutbox.size());
}

// Hold sOutMutex. The disk copy is brought up to date by the receive thread (PersistOutboxIfDirty).
static void OutboxPushLocked(const std::string& packet) {
    OutboxEntry entry;
    entry.seed = g_loadedMasterSeed.load();
    entry.heldAt = (int64_t)std::time(nullptr);
    entry.scope = sScope;
    entry.packet = packet;
    if (Core::OutboxPush(sOutbox, std::move(entry)))
        ComboLog::Warn() << "[ComboShip][Anchor] co-op outbox full, dropped the oldest held packet\n";
    sOutboxCount.store((int)sOutbox.size());
    sOutboxDirty = true;
}

// Hold sOutMutex. Packets that were written to a socket but never confirmed: they are older than
// anything held since, so they go to the FRONT, in their original order.
static void OutboxPushFrontLocked(std::vector<std::string>& packets) {
    const uint32_t seed = g_loadedMasterSeed.load();
    const int64_t now = (int64_t)std::time(nullptr);
    for (auto it = packets.rbegin(); it != packets.rend(); ++it) {
        OutboxEntry entry;
        entry.seed = seed;
        entry.heldAt = now;
        entry.scope = sScope;
        entry.packet = std::move(*it);
        sOutbox.push_front(std::move(entry));
    }
    while (sOutbox.size() > Core::kOutboxMaxEntries)
        sOutbox.pop_back(); // keep the oldest: the newest are the most likely to be covered by a resync
    sOutboxCount.store((int)sOutbox.size());
    if (!packets.empty())
        sOutboxDirty = true;
}

// Network thread, while connected: move the held packets that belong to this room and to the loaded
// playthrough into the send queue (rules: Core::OutboxTakeSendable). Waits for the HANDSHAKE (the
// server drops anything before it) and for the server to confirm our client id, so the packets can be
// restamped with it. Entries of another save slot or room stay held. Returns how many were queued.
static int FlushOutbox() {
    if (sOutboxCount.load() == 0)
        return 0;
    const uint32_t seed = g_loadedMasterSeed.load();
    const uint32_t ownId = sOwnIdThisConn.load();
    size_t sent = 0, expired = 0;
    {
        std::lock_guard<std::mutex> lk(sOutMutex);
        if (!sHandshakeQueued)
            return 0; // the game thread has not introduced this connection yet
        if (ownId == 0 &&
            std::chrono::steady_clock::now() - sHandshakeAt < std::chrono::seconds(kFlushOwnIdWaitSeconds))
            return 0; // roster not here yet
        Core::OutboxFlush flush = Core::OutboxTakeSendable(sOutbox, seed, sScope, ownId, (int64_t)std::time(nullptr));
        sent = flush.send.size();
        expired = flush.expired;
        for (auto& p : flush.send)
            sOutQueue.push(std::move(p));
        sOutboxCount.store((int)sOutbox.size());
        if (sent != 0 || expired != 0)
            sOutboxDirty = true;
    }
    if (sent != 0 || expired != 0)
        ComboLog::Info() << "[ComboShip][Anchor] outbox flush: " << sent << " sent, " << expired << " expired, "
                         << sOutboxCount.load() << " still held (other slot/room)";
    return (int)sent;
}

// Combo-owned Anchor roster/presence. A game's Anchor only drains packets while it's the foreground
// game, so its per-game roster goes stale when dormant. The launcher sees every packet on this
// never-dormant thread, so it keeps ONE always-live roster the room window reads (display-only; games
// keep their own roster for puppets/save-apply).
struct ClientInfo {
    uint32_t clientId = 0;
    std::string name = "???";
    uint8_t r = 255, g = 255, b = 255;
    std::string teamId = "default";
    bool online = false;
    uint32_t seed = 0;
    std::string clientVersion;
    bool isSaveLoaded = false;
    bool isGameComplete = false;
    int16_t rawScene = 0;
    int game = 0; // 0 = OOT, 1 = MM
};
struct RoomState {
    uint32_t ownerClientId = 0;
    int pvpMode = 1;
    int showLocationsMode = 1;
    int teleportMode = 1;
    int syncItemsAndFlags = 1;
};
static std::mutex sRosterMutex;
static std::map<uint32_t, ClientInfo> sRoster;
static RoomState sRoomState;
static uint32_t sOwnClientId = 0;

// Fill a ClientInfo from a client JSON object (schema mirrors soh PrepClientState / JsonConversions).
// MM namespaces its sceneNum (>= 1000) and tags packets originGame=="mm"; either flags the MM side.
static void ParseClient(const nlohmann::json& c, const std::string& originGame, ClientInfo& info) {
    info.clientId = c.value("clientId", (uint32_t)0);
    info.name = c.value("name", std::string("???"));
    if (c.contains("color") && c["color"].is_object()) {
        info.r = c["color"].value("r", 255);
        info.g = c["color"].value("g", 255);
        info.b = c["color"].value("b", 255);
    }
    info.clientVersion = c.value("clientVersion", std::string());
    info.teamId = c.value("teamId", std::string("default"));
    info.online = c.value("online", false);
    info.seed = c.value("seed", (uint32_t)0);
    info.isSaveLoaded = c.value("isSaveLoaded", false);
    info.isGameComplete = c.value("isGameComplete", false);
    int32_t sceneNum = c.value("sceneNum", 0);
    bool mm = originGame == "mm" || sceneNum >= 1000;
    info.game = mm ? 1 : 0;
    info.rawScene = (int16_t)(mm ? sceneNum - 1000 : sceneNum);
}

// Parse the presence/room packets into the roster (called on the receive thread, before forwarding).
// Co-op hardening (2026-11-13): a teammate's online flag flipped (or they joined/left the room).
struct PresenceChange {
    std::string name;
    bool online;
};

// Hold sRosterMutex. Team of the self row (== gRemote.Anchor.TeamId), "default" until known.
static std::string OwnTeamLocked() {
    auto it = sRoster.find(sOwnClientId);
    return it != sRoster.end() ? it->second.teamId : std::string("default");
}

static void UpdateRosterFromPacket(const std::string& packet) {
    // Co-op hardening (2026-11-13): this runs for EVERY packet in both directions, including per-frame
    // PLAYER_UPDATEs with whole joint tables. Only the three roster types matter, so skip the full JSON
    // parse unless the text can be one of them.
    if (packet.find("CLIENT_STATE\"") == std::string::npos && packet.find("ROOM_STATE\"") == std::string::npos)
        return;
    std::vector<PresenceChange> presence;
    try {
        auto pj = nlohmann::json::parse(packet);
        std::string type = pj.value("type", std::string());
        std::string origin = pj.value("originGame", std::string());
        if (type == "ALL_CLIENT_STATE") {
            std::lock_guard<std::mutex> lk(sRosterMutex);
            std::map<uint32_t, ClientInfo> prev;
            prev.swap(sRoster);
            for (auto& c : pj.value("state", nlohmann::json::array())) {
                ClientInfo info;
                ParseClient(c, "", info); // array entries carry no originGame; sceneNum tags MM
                if (c.value("self", false)) {
                    sOwnClientId = info.clientId;
                    sOwnIdThisConn.store(info.clientId); // unblocks FlushOutbox (restamp with this id)
                }
                if (!c.contains("online")) { // no presence info in this entry: keep the last known flag
                    auto p = prev.find(info.clientId);
                    info.online = p != prev.end() && p->second.online;
                }
                sRoster[info.clientId] = info;
            }
            // Presence: the first roster after (re)connecting only seeds — never a burst of "online" toasts.
            if (sPresenceSeeded) {
                const std::string ownTeam = OwnTeamLocked();
                for (auto& [cid, c] : sRoster) {
                    if (cid == sOwnClientId || c.teamId != ownTeam)
                        continue;
                    auto p = prev.find(cid);
                    bool wasOnline = p != prev.end() && p->second.online;
                    if (wasOnline != c.online)
                        presence.push_back({ c.name, c.online });
                }
                for (auto& [cid, c] : prev) {
                    if (cid != sOwnClientId && c.online && c.teamId == ownTeam && !sRoster.count(cid))
                        presence.push_back({ c.name, false }); // left the room entirely
                }
            }
            sPresenceSeeded = true;
        } else if (type == "UPDATE_CLIENT_STATE") {
            uint32_t cid = pj.value("clientId", (uint32_t)0);
            if (cid != 0 && pj.contains("state")) {
                std::lock_guard<std::mutex> lk(sRosterMutex);
                ClientInfo info;
                ParseClient(pj["state"], origin, info);
                info.clientId = cid;
                auto p = sRoster.find(cid);
                if (p != sRoster.end()) {
                    // A state without an "online" field (our own outbound copy, some server notices) says
                    // nothing about presence — keep what we had instead of reading it as "offline".
                    if (!pj["state"].contains("online"))
                        info.online = p->second.online;
                    else if (sPresenceSeeded && cid != sOwnClientId && p->second.online != info.online &&
                             info.teamId == OwnTeamLocked())
                        presence.push_back({ info.name, info.online });
                } else if (sPresenceSeeded && cid != sOwnClientId && info.online && info.teamId == OwnTeamLocked()) {
                    presence.push_back({ info.name, true }); // joined after us
                }
                sRoster[cid] = info;
            }
        } else if (type == "UPDATE_ROOM_STATE" && pj.contains("state")) {
            auto s = pj["state"];
            std::lock_guard<std::mutex> lk(sRosterMutex);
            sRoomState.ownerClientId = s.value("ownerClientId", (uint32_t)0);
            sRoomState.pvpMode = s.value("pvpMode", 1);
            sRoomState.showLocationsMode = s.value("showLocationsMode", 1);
            sRoomState.teleportMode = s.value("teleportMode", 1);
            sRoomState.syncItemsAndFlags = s.value("syncItemsAndFlags", 1);
        }
        // UPDATE_TEAM_STATE (save blob) + PLAYER_UPDATE (high-rate puppet coords) are display-irrelevant.
    } catch (...) { ComboLog::Caught("reading a co-op room update"); }
    // Outside sRosterMutex: the toast export takes the game's own notification lock.
    for (const auto& p : presence) {
        const std::string who = (p.name.empty() || p.name == "???") ? std::string("Teammate") : p.name;
        Toast(who.c_str(), p.online ? "is" : "went", p.online ? "online" : "offline",
              "gRemote.Anchor.PartnerFeed.Presence");
    }
}

// Roster snapshot for comboui's room window: { ownClientId, room{...}, clients[...] }. areaVisible +
// isOwner + self are resolved here (the launcher owns room-state); comboui resolves scene NAMES and
// version/seed mismatch itself. ownTeam comes from the self entry's teamId (== gRemote.Anchor.TeamId).
static const char* Combo_Anchor_GetRoster() {
    static std::string cached;
    try {
        std::lock_guard<std::mutex> lk(sRosterMutex);
        std::string ownTeam = "default";
        auto selfIt = sRoster.find(sOwnClientId);
        if (selfIt != sRoster.end())
            ownTeam = selfIt->second.teamId;
        int showLoc = sRoomState.showLocationsMode;

        nlohmann::json clients = nlohmann::json::array();
        for (auto& [cid, c] : sRoster) {
            bool isOwnTeam = c.teamId == ownTeam;
            bool areaVisible = c.isSaveLoaded && (showLoc == 2 || (showLoc == 1 && isOwnTeam));
            nlohmann::json e;
            e["clientId"] = cid;
            e["name"] = c.name;
            e["color"] = { { "r", c.r }, { "g", c.g }, { "b", c.b } };
            e["teamId"] = c.teamId;
            e["online"] = c.online;
            e["self"] = (cid == sOwnClientId);
            e["game"] = c.game == 1 ? "mm" : "oot";
            e["rawScene"] = c.rawScene;
            e["isOwner"] = (cid == sRoomState.ownerClientId);
            e["isSaveLoaded"] = c.isSaveLoaded;
            e["isGameComplete"] = c.isGameComplete;
            e["areaVisible"] = areaVisible;
            e["clientVersion"] = c.clientVersion;
            e["seed"] = c.seed;
            clients.push_back(e);
        }
        nlohmann::json out;
        out["ownClientId"] = sOwnClientId;
        out["room"] = { { "ownerClientId", sRoomState.ownerClientId },
                        { "pvpMode", sRoomState.pvpMode },
                        { "showLocationsMode", showLoc },
                        { "teleportMode", sRoomState.teleportMode },
                        { "syncItemsAndFlags", sRoomState.syncItemsAndFlags } };
        out["clients"] = clients;
        // Co-op hardening (2026-11-13): link health for the network panel / diagnostics bundle.
        out["link"] = { { "connected", sConnected.load() },
                        { "enabled", sEnabled.load() },
                        { "outboxPending", sOutboxCount.load() } };
        cached = out.dump();
    } catch (...) {
        ComboLog::Caught("building the co-op roster", true);
        cached = "{}";
    }
    return cached.c_str();
}

// Anchor's "Show locations" room setting: everyone sees everyone's area. Any other value keeps areas from some or all
// players, so Discord must not show one either.
static constexpr int kShowLocationsEveryone = 2;

struct DiscordRoomInfo {
    int playersOnline = 0; // 0 outside a room
    bool locationsHidden = false;
};

// What Discord Rich Presence may say about the Anchor room: the player count and whether areas are hidden. Never the
// room's name or id.
static DiscordRoomInfo Combo_Anchor_DiscordRoomInfo() {
    DiscordRoomInfo info;
    if (!sConnected)
        return info;
    std::lock_guard<std::mutex> lk(sRosterMutex);
    for (const auto& entry : sRoster) {
        if (entry.second.online)
            ++info.playersOnline;
    }
    info.locationsHidden = sRoomState.showLocationsMode != kShowLocationsEveryone;
    return info;
}

// Background loop: connect, then relay outbound packets and feed inbound packets to the active
// game. Mirrors soh's original Network::ReceiveFromServer framing (NUL-delimited JSON), only the
// socket now lives in the launcher so it persists across transitions.
//
// Co-op hardening (2026-11-13):
//  - waits up to kPollMs for inbound data instead of polling with a 0 timeout (the old loop spun one
//    CPU core at 100% for the whole session);
//  - a failed/short send ends the connection and moves every unsent save-affecting packet into the
//    outbox, which is flushed after the next handshake, instead of silently losing it;
//  - TCP keepalive (ComboNet_EnableKeepAlive) so a dead link (Wi-Fi drop, router reset) is noticed
//    within ~30 s and reconnected, instead of hanging "connected" forever;
//  - host resolution is retried (a DNS hiccup at boot used to disable Anchor for the whole session);
//  - link toasts: lost / reconnected / held items delivered.
//
// Co-op next (2026-11-13): this thread no longer calls SOH_Anchor_OnConnected / OnDisconnected /
// MM_Anchor_Activate. It only flips the link state (SetLinkLocked); the game thread reacts in
// SyncLinkOnGameThread. The only game entry points left on this thread are the two RecvJson exports
// (enqueue under the game's own mutex) and the thread-safe toast.
constexpr int kPollMs = 5;
constexpr int kOutboxCheckMs = 250;
constexpr int kSleepSliceMs = 100;                  // how often a long wait looks at sEnabled
constexpr size_t kMaxFrameBytes = 16 * 1024 * 1024; // an unterminated frame past this is not a packet: drop the link

// Hold sOutMutex. Everything still queued for a socket that just died: keep the save-affecting part.
static void HoldUnsentLocked(std::queue<std::string>& unsent) {
    while (!unsent.empty()) {
        if (Core::IsDurablePacketType(Core::PacketType(unsent.front())))
            OutboxPushLocked(unsent.front());
        unsent.pop();
    }
}

// Receive thread, for every inbound packet before it is handed to the games. False = consumed here.
//  - our own ack marker coming back: confirms what was written before it;
//  - UPDATE_TEAM_STATE: lets the next parked team-state request out, and loses the queue entries this
//    client already has (same reply twice, or packets that also arrived live);
//  - a save-affecting packet whose id was already passed on: dropped.
// Packets without an id (older fork builds, plain SoH Anchor) pass untouched.
static bool AcceptInbound(std::string& packet) {
    const char* text = packet.c_str();
    if (std::strstr(text, Core::kAckMarkType) != nullptr) {
        if (const uint32_t number = Core::AckMarkNumber(packet, sOwnIdThisConn.load()); number != 0) {
            sInFlight.OnMarkerEchoed(number);
            sMarkerProven = true;
            return false;
        }
    }
    if (Core::LooksLikeTeamState(text)) {
        {
            std::lock_guard<std::mutex> lk(sOutMutex);
            std::string next = sTeamReqGate.OnReply(SteadyNowMs());
            if (!next.empty() && sConnected && sHandshakeQueued)
                sOutQueue.push(std::move(next));
        }
        if (std::strstr(text, Core::kPacketIdField) != nullptr) {
            size_t removed = 0;
            {
                std::lock_guard<std::mutex> lk(sSeenMutex);
                removed = Core::FilterTeamStateQueue(packet, sSeenIds);
            }
            if (removed != 0)
                ComboLog::Info() << "[ComboShip][Anchor] team-state queue: skipped " << removed
                                 << " packet(s) this client already has";
        }
        return true;
    }
    if (Core::HasTopLevelPacketId(text)) {
        const std::string id = Core::PacketId(packet);
        if (!id.empty()) {
            std::lock_guard<std::mutex> lk(sSeenMutex);
            if (!sSeenIds.Insert(id)) {
                ComboLog::Info() << "[ComboShip][Anchor] dropped a duplicate packet (" << id << ")";
                return false;
            }
        }
    }
    return true;
}

// Inside a catch block: say what was thrown. Nothing may unwind out of the receive thread (that ends the program).
static void LogCurrentException(const char* where) {
    try {
        throw;
    } catch (const std::exception& e) {
        ComboLog::Error() << "[ComboShip][Anchor] error while " << where << ": " << e.what();
    } catch (...) { ComboLog::Error() << "[ComboShip][Anchor] unknown error while " << where; }
}

static void SleepWhileEnabled(int seconds) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    while (sEnabled && std::chrono::steady_clock::now() < until)
        std::this_thread::sleep_for(std::chrono::milliseconds(kSleepSliceMs));
}

// The socket of a connection that ended (or failed half-way) and what it left behind.
static void EndConnection(TCPsocket socket, SDLNet_SocketSet set) {
    if (set)
        SDLNet_FreeSocketSet(set);
    SDLNet_TCP_Close(socket);
    {
        // Packets the game queued after the last drain would otherwise sit in sOutQueue until the
        // next connection; hold the save-affecting part now so it is persisted.
        std::lock_guard<std::mutex> lk(sOutMutex);
        SetLinkLocked(false); // the game thread tells soh's Anchor (SyncLinkOnGameThread)
        sHandshakeQueued = false;
        HoldUnsentLocked(sOutQueue);
        // Written to the socket but never confirmed by a marker: the server may or may not have them.
        // Send them again on the next connection; receivers drop the copy they already have (packet
        // id). Only once this server has proven that it echoes markers at all.
        std::vector<std::string> unconfirmed = sInFlight.TakeUnconfirmed();
        if (sMarkerProven && !unconfirmed.empty()) {
            ComboLog::Info() << "[ComboShip][Anchor] " << unconfirmed.size()
                             << " sent packet(s) were not confirmed by the server, holding them again";
            OutboxPushFrontLocked(unconfirmed);
        }
    }
    PersistOutboxIfDirty();
}

static void ReceiveLoop() {
    IPaddress address;
    while (sEnabled && SDLNet_ResolveHost(&address, sHost.c_str(), sPort) == -1) {
        ComboLog::Warn() << "[ComboShip][Anchor] ResolveHost failed (retrying): " << SDLNet_GetError();
        for (int i = 0; i < 50 && sEnabled; i++)
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    std::string received;
    bool lostToastShown = false;
    int reconnectWaitSeconds = 0;
    while (sEnabled) {
        TCPsocket socket = nullptr;
        while (sEnabled && !socket) {
            socket = SDLNet_TCP_Open(&address);
            if (!socket && sEnabled) {
                PersistOutboxIfDirty(); // packets held while offline survive a quit or crash
                // Back off between attempts so an unreachable server doesn't spin a core at 100%.
                std::this_thread::sleep_for(std::chrono::seconds(1));
            }
        }
        if (!sEnabled) {
            if (socket)
                SDLNet_TCP_Close(socket);
            break;
        }
        const auto connectedAt = std::chrono::steady_clock::now();
        SDLNet_SocketSet set = nullptr;
        try {
            if (!ComboNet_EnableKeepAlive(socket))
                ComboLog::Warn()
                    << "[ComboShip][Anchor] TCP keepalive unavailable; dead links are detected by send errors only\n";

            received.clear();
            const bool reconnect = sEverConnected.exchange(true);
            {
                // Whatever the previous connection left unsent is stale ordering-wise (it would precede the
                // new HANDSHAKE): hold the save-affecting part, drop the rest. Then go live.
                std::lock_guard<std::mutex> lk(sOutMutex);
                LoadOutboxFromDiskLocked();
                std::queue<std::string> leftover;
                leftover.swap(sOutQueue);
                HoldUnsentLocked(leftover);
            }
            PersistOutboxIfDirty();
            {
                std::lock_guard<std::mutex> lk(sRosterMutex);
                sPresenceSeeded = false; // the first roster of this connection only seeds presence
            }
            sOwnIdThisConn.store(0); // not confirmed for this connection yet
            {
                // Go live. The game thread notices the new epoch on its next frame and sends the HANDSHAKE
                // (SyncLinkOnGameThread); until that is queued, Send() holds or drops everything else.
                std::lock_guard<std::mutex> lk(sOutMutex);
                sHandshakeQueued = false;
                sTeamReqGate.Reset(); // nothing is on the wire of this connection yet
                SetLinkLocked(true);
            }
            uint32_t markerNumber = 0; // ack markers are numbered per connection
            if (!reconnect)
                Toast("Co-op", "connected", "", "gRemote.Anchor.PartnerFeed.Connection");

            set = SDLNet_AllocSocketSet(1);
            SDLNet_TCP_AddSocket(set, socket);
            auto nextOutboxCheck = std::chrono::steady_clock::now();

            while (sEnabled && sConnected) {
                // Held packets go out once the game thread has queued the HANDSHAKE, the server has
                // confirmed our client id, and the loaded slot proves they belong to this playthrough.
                // Checked a few times per second, not per 5 ms spin: entries of another slot or room can
                // sit here for hours.
                if (const auto tick = std::chrono::steady_clock::now(); tick >= nextOutboxCheck) {
                    nextOutboxCheck = tick + std::chrono::milliseconds(kOutboxCheckMs);
                    // "reconnected" only once the link has held, and only after "connection lost" was shown: a server
                    // that accepts and closes would otherwise toast on every attempt.
                    if (lostToastShown && tick - connectedAt >= std::chrono::seconds(Core::kStableConnectionSeconds)) {
                        Toast("Co-op", "reconnected", "", "gRemote.Anchor.PartnerFeed.Connection");
                        lostToastShown = false;
                    }
                    if (int flushed = FlushOutbox(); flushed > 0) {
                        std::string n = std::to_string(flushed) + (flushed == 1 ? " held update" : " held updates");
                        Toast("Co-op", "sent", n.c_str(), "gRemote.Anchor.PartnerFeed.Connection");
                    }
                    PersistOutboxIfDirty(); // also covers packets Send() held while waiting for the handshake
                    // A team-state request that got no answer must not block the other game's forever.
                    std::lock_guard<std::mutex> lk(sOutMutex);
                    std::string next = sTeamReqGate.OnTick(SteadyNowMs());
                    if (!next.empty() && sHandshakeQueued)
                        sOutQueue.push(std::move(next));
                }

                // Drain outbound queue (packets handed to us by the game via Send()).
                std::queue<std::string> toSend;
                {
                    std::lock_guard<std::mutex> lk(sOutMutex);
                    toSend.swap(sOutQueue);
                }
                bool sendFailed = false;
                while (!toSend.empty()) {
                    const std::string& p = toSend.front();
                    // Include the NUL delimiter in the framing (matches Network::SendDataToRemote).
                    const int want = (int)p.size() + 1;
                    if (SDLNet_TCP_Send(socket, p.c_str(), want) < want) {
                        ComboLog::Warn() << "[ComboShip][Anchor] send failed: " << SDLNet_GetError();
                        sendFailed = true;
                        break;
                    }
                    if (Core::HasTopLevelPacketId(p.c_str()))
                        sInFlight.OnSent(p); // save-affecting: wait for the server to confirm it
                    toSend.pop();
                }
                // Ask the server to confirm what was just written: a marker addressed to ourselves. It can
                // only be written once the server has told us our client id on this connection.
                if (!sendFailed && sInFlight.HasUnmarked()) {
                    if (const uint32_t ownId = sOwnIdThisConn.load(); ownId != 0) {
                        const std::string mark = Core::MakeAckMark(ownId, markerNumber + 1);
                        const int want = (int)mark.size() + 1;
                        if (SDLNet_TCP_Send(socket, mark.c_str(), want) < want) {
                            ComboLog::Warn() << "[ComboShip][Anchor] send failed: " << SDLNet_GetError();
                            sendFailed = true;
                        } else {
                            sInFlight.OnMarkerSent(++markerNumber);
                        }
                    }
                }
                if (sendFailed) {
                    // The failed packet is still at toSend's front: it was never framed completely, so the
                    // server dropped it with the connection. Hold it and everything behind it.
                    std::lock_guard<std::mutex> lk(sOutMutex);
                    HoldUnsentLocked(toSend);
                    HoldUnsentLocked(sOutQueue);
                    SetLinkLocked(false);
                    break; // persisted below, after the socket is closed
                }

                // Wait briefly for inbound data (also paces this loop; outbound latency stays <= kPollMs).
                int ready = SDLNet_CheckSockets(set, kPollMs);
                if (ready == -1)
                    break;
                if (ready == 0)
                    continue;

                // A-M1: 64 KiB reads (was 512 B).
                static thread_local std::vector<char> buf(64 * 1024);
                int len = SDLNet_TCP_Recv(socket, buf.data(), (int)buf.size());
                if (len <= 0)
                    break;
                received.append(buf.data(), len);

                size_t pos = received.find('\0');
                while (pos != std::string::npos) {
                    std::string packet = received.substr(0, pos);
                    received.erase(0, pos + 1);
                    pos = received.find('\0');
                    if (packet.empty()) // A-M1: empty frames reached both DLLs as parse errors at connect
                        continue;
                    if (!AcceptInbound(packet))
                        continue; // our own ack marker, or a save-affecting packet we already passed on
                    // Keep the always-live combo roster in sync before forwarding (fixes dormant staleness).
                    UpdateRosterFromPacket(packet);
                    // A6: feed every packet to BOTH games. Each RecvJson only enqueues (thread-safe). The
                    // active game drains+handles it on its tick; the dormant game applies its save-affecting
                    // subset via PumpDormant (driven by the active game's per-frame pump call), so a
                    // teammate's progression registers in the dormant game's save live.
                    if (SOH_Anchor_RecvJson)
                        SOH_Anchor_RecvJson(packet.c_str());
                    if (MM_Anchor_RecvJson)
                        MM_Anchor_RecvJson(packet.c_str());
                }
                if (received.size() > kMaxFrameBytes) { // what is left has no NUL: one frame, still unfinished
                    ComboLog::Warn() << "[ComboShip][Anchor] frame over " << kMaxFrameBytes
                                     << " bytes without an end, dropping the link";
                    break;
                }
            }

        } catch (...) { LogCurrentException("serving the connection"); }

        try {
            EndConnection(socket, set);
        } catch (...) { LogCurrentException("ending the connection"); }
        if (sEnabled && !lostToastShown) {
            Toast("Co-op", "connection lost", "reconnecting...", "gRemote.Anchor.PartnerFeed.Connection");
            lostToastShown = true;
        }
        // Don't hammer a server that closes us right after accepting: wait longer after each short connection.
        const auto lasted =
            std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - connectedAt);
        reconnectWaitSeconds = Core::ReconnectWaitSeconds(reconnectWaitSeconds, (int)lasted.count());
        SleepWhileEnabled(reconnectWaitSeconds);
    }
}

// Registered into the game as the connect request (Network::Enable redirects here).
static void Connect(const char* host, uint16_t port) {
    if (sEnabled)
        return;
    if (Combo_ApFileLoaded()) {
        ComboLog::Warn() << "[ComboShip] Anchor: not connecting, the loaded file is an Archipelago file";
        Toast("Co-op", "is off in Archipelago files", "", nullptr);
        return;
    }
    static bool sNetInit = false;
    if (!sNetInit) {
        SDLNet_Init();
        sNetInit = true;
    }
    sHost = host ? host : "";
    sPort = port;
    {
        // The room is not known until our HANDSHAKE passes through Send(); packets held before that
        // carry no scope and are adopted by the room that handshake names.
        std::lock_guard<std::mutex> lk(sOutMutex);
        sScope.clear();
    }
    sMarkerProven = false; // possibly another server: it has to echo a marker first
    sEverConnected = false;
    sEnabled = true;
    if (sThread.joinable())
        sThread.join();
    sThread = std::thread(ReceiveLoop);
}

// Registered into the game as the disconnect request (Network::Disable redirects here).
static void Disconnect() {
    if (!sEnabled)
        return;
    sEnabled = false;
    {
        std::lock_guard<std::mutex> lk(sOutMutex);
        SetLinkLocked(false);
    }
    if (sThread.joinable())
        sThread.join();
    {
        std::lock_guard<std::mutex> lk(sOutMutex);
        sHandshakeQueued = false;
        std::queue<std::string> empty;
        sOutQueue.swap(empty);
    }
    // Held while the loop was already gone (or between its last write and exit). The receive thread is
    // joined, so this is the only writer. The outbox itself is kept (memory + disk): turning co-op off
    // and on again, or quitting, must not lose progress a teammate hasn't received yet. It is flushed
    // on the next connection to this room with this seed loaded.
    PersistOutboxIfDirty();
}

// Registered into the game as the send callback (Network::SendDataToRemote redirects here).
static void Send(const char* json) {
    if (!json)
        return;
    // Our own scene/room-state is broadcast OUTBOUND (never echoed inbound), so parse it here too or the
    // self roster row would freeze at its join value.
    UpdateRosterFromPacket(json);
    // Cheap pre-checks so the per-frame pose packets never pay for a JSON parse (see the header).
    const bool special = std::strstr(json, "\"type\":\"HANDSHAKE\"") != nullptr || Core::MightBeDurable(json) ||
                         Core::LooksLikeTeamStateRequest(json);
    if (!special) {
        // Live-only traffic: goes out if the connection is usable, is dropped otherwise (MM keeps
        // sending poses while offline, which used to pile up unbounded here).
        std::lock_guard<std::mutex> lk(sOutMutex);
        if (sConnected && sHandshakeQueued)
            sOutQueue.push(json);
        return;
    }

    std::string packet(json);
    const std::string type = Core::PacketType(packet);
    const bool durable = Core::IsDurablePacketType(type);
    // Co-op next block 2: every save-affecting packet gets its id here, once, before it is queued or
    // held. Receivers drop a second copy, which is what makes re-sending after a drop safe.
    if (durable)
        packet = Core::StampPacketId(packet, NextPacketId());

    std::lock_guard<std::mutex> lk(sOutMutex);
    if (!sEnabled)
        return;
    if (type == "HANDSHAKE") {
        // Exactly one per connection: without a socket there is nobody to greet, and a second one on
        // the same socket makes the server disconnect "the other session with this client id" — us.
        if (sConnected && !sHandshakeQueued) {
            // It names the room: that is the scope of everything held from now on, and of what was
            // held on the way here.
            sScope = Core::MakeScope(sHost, sPort, Core::HandshakeRoomId(packet));
            if (Core::OutboxAdoptScope(sOutbox, sScope) != 0)
                sOutboxDirty = true;
            sOutQueue.push(std::move(packet));
            sHandshakeQueued = true;
            sHandshakeAt = std::chrono::steady_clock::now();
        }
        return;
    }
    if (sConnected && sHandshakeQueued) {
        // One team-state request on the wire at a time; the others wait for its answer (AcceptInbound)
        // or a timeout (ReceiveLoop).
        if (type == "REQUEST_TEAM_STATE" &&
            !sTeamReqGate.OnRequest(Core::PacketStringField(packet, "originGame"), packet, SteadyNowMs()))
            return;
        sOutQueue.push(std::move(packet));
        return;
    }
    // Co-op hardening (2026-11-13): no usable connection (down, or up but not introduced yet — the
    // server drops everything before the HANDSHAKE). Hold save-affecting packets for the next flush;
    // drop the rest.
    if (durable)
        OutboxPushLocked(packet); // written to disk by the network thread (PersistOutboxIfDirty), not here
}

// Called during launcher shutdown, BEFORE any game DLL is unloaded: the receive thread calls
// into soh.dll exports, so it must be joined while soh.dll is still mapped (joining across a
// FreeDll boundary would run under the loader lock).
static void Shutdown() {
    Disconnect();
}

// Called by the game-switch loop on every transition. Routes inbound packets to the new active
// game and activates/deactivates MM's Anchor. OOT self-reactivates through its own GameInteractor
// hooks (OnSceneSpawnActors/OnPlayerUpdate) when it resumes, so it needs no explicit activate.
static void SetActiveGame(int game /* 0 = OOT, 1 = MM */) {
    sActiveGame.store(game);
    g_discordSnapshotDue.store(true);
    g_comboHealthActiveGame = (game == 1) ? ComboRando::GAME_MM : ComboRando::GAME_OOT;
    if (game == 1) {
        if (MM_Anchor_Activate)
            MM_Anchor_Activate();
    } else {
        if (MM_Anchor_Deactivate)
            MM_Anchor_Deactivate();
    }
}

// Game thread, once per frame (first thing in PumpDormant). Applies link changes the receive thread
// only recorded in sLinkEpoch:
//  - down: soh's Anchor drops its connected-only hooks;
//  - up:   OOT's OnConnected sends the room HANDSHAKE (establishes our client id) whichever game is
//          foreground. If MM is the active game (connected while already in MM, or resumed straight
//          into it), MM is activated too so it announces its presence — it otherwise only announces on
//          a transition or scene load. Then the full both-games resync (bug 2): both requests go out
//          unconditionally (dormant-safe), so a late joiner/reconnect pulls the peer's OOT AND MM
//          progress, and this client's own dormant sibling gets asked too.
// A drop + reconnect between two frames shows up as a jump by 2: down and up are both replayed.
static void SyncLinkOnGameThread() {
    static uint32_t sAppliedEpoch = 0; // game thread only
    const uint32_t epoch = sLinkEpoch.load();
    if (epoch == sAppliedEpoch)
        return;
    if ((sAppliedEpoch & 1) != 0 && SOH_Anchor_OnDisconnected)
        SOH_Anchor_OnDisconnected();
    sAppliedEpoch = epoch;
    if ((epoch & 1) == 0)
        return;
    if (SOH_Anchor_OnConnected)
        SOH_Anchor_OnConnected();
    if (sActiveGame.load() == 1 && MM_Anchor_Activate)
        MM_Anchor_Activate();
    if (SOH_Anchor_RequestResync)
        SOH_Anchor_RequestResync();
    if (MM_Anchor_RequestResync)
        MM_Anchor_RequestResync();
}
} // namespace ComboAnchor

// ComboShip: shutdown watchdog. Closing the window could leave the process alive (owner 2026-11-14: "closing the game
// window is leaving something running that locks the saves") -- a teardown step stuck on a thread join, an unreachable
// Anchor relay's blocking connect, an audio/controller shutdown or a library unload -- and a live process keeps
// ComboShip-data's .instance.lock, so later launches ran from an empty ComboShip-data-N. Saves are written during
// play (the save writer gets kSaveWriterShutdownBudget of teardown to finish them), so once teardown has had 10 s the
// process ends anyway, and logs/shutdown-watchdog.log names the step it was stuck in (spdlog is gone by then).
static constexpr auto kShutdownWatchdogTimeout = std::chrono::seconds(10);
// From the watchdog's start, the save writer's time to put the last saves on disk, short of the watchdog so it can
// still report what it could not write.
static constexpr auto kSaveWriterShutdownBudget = std::chrono::seconds(8);
static_assert(kSaveWriterShutdownBudget < kShutdownWatchdogTimeout);
static std::atomic<const char*> sShutdownStage{ "start" };
static void ShutdownStage(const char* stage) {
    sShutdownStage.store(stage);
    std::cerr << "[ComboShip] shutdown: " << stage << std::endl;
}
// logs/shutdown-watchdog.log: teardown trouble, written when spdlog is already gone.
static void AppendShutdownLog(const std::string& what) {
    std::ofstream out("logs/shutdown-watchdog.log", std::ios::app);
    if (!out)
        return;
    const std::time_t now = std::time(nullptr);
    char when[32];
    std::strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", std::localtime(&now));
    out << when << " " << what << std::endl;
}
static void StartShutdownWatchdog() {
    std::thread([]() {
        std::this_thread::sleep_for(kShutdownWatchdogTimeout);
        const char* stage = sShutdownStage.load();
        std::cerr << "[ComboShip] shutdown watchdog: teardown stuck in '" << stage << "' for 10 s, forcing exit"
                  << std::endl;
        AppendShutdownLog(std::string("teardown stuck in '") + stage + "' for 10 s; forced exit");
#ifdef _WIN32
        TerminateProcess(GetCurrentProcess(), 0);
#else
        _exit(0);
#endif
    }).detach();
}

// Quit: the save writer puts what it still holds on disk and stops (ComboContainerWriter.h). What it could not write by
// the deadline, and writes that failed or needed a rename retry since the game in play last logged, are reported
// here: spdlog is gone by now.
static void Combo_FinishSaveWrites(std::chrono::steady_clock::time_point deadline) {
    auto& writer = ComboContainerIo::SharedWriter();
    const int unwritten = writer.Stop(deadline);
    ComboSaveTiming::ContainerWriterReport report;
    writer.TakeReport(&report);
    const std::string described = ComboSaveTiming::DescribeWriterReport(report);
    std::cerr << "[ComboShip] shutdown: " << described << std::endl;
    if ((report.failed > 0) || (report.renameRetried > 0))
        AppendShutdownLog(described);
    if (unwritten > 0) {
        const std::string lost = std::to_string(unwritten) +
                                 " save snapshot(s) not on disk by the shutdown deadline; the last saves of those "
                                 "slots are lost";
        std::cerr << "[ComboShip] ERROR: " << lost << std::endl;
        AppendShutdownLog(lost);
    }
}

// Cross-game delivery dispatcher (issue #3). Registered into BOTH DLLs; invoked by the collector
// game's foreign-check detection (local) and the active game's Anchor receive handler (network).
// Grants into the TARGET game's resident save via its save-only export (target is usually the
// dormant game, so its save isn't mutating underneath us). See docs/deviations/rando.md.
static std::set<std::string> sAppliedCrossChecks; // dedup: the same wire packet can reach both DLLs
static uint32_t sCrossItemDedupSeed = 0;          // scoped per-seed (ResetCrossItemDedupForSeed)
// Reset runs on the generation worker; deliver runs on the game thread — both mutate the set.
static std::mutex sAppliedCrossChecksMutex;

// Clears the dedup set whenever the active seed changes (regen/new-file), so a check name reused
// across seeds isn't silently dropped as a stale "already delivered" duplicate.
static void ResetCrossItemDedupForSeed(uint32_t seed) {
    std::lock_guard<std::mutex> lock(sAppliedCrossChecksMutex);
    if (seed != sCrossItemDedupSeed) {
        sAppliedCrossChecks.clear();
        sCrossItemDedupSeed = seed;
    }
}

// ComboShip (#136): defined below; the cross-grant re-evaluates the combined goal (see DeliverCrossItem).
static void Combo_OnTriforceProgress(int game, int fileNum);

// ComboShip (owner 2026-11-14: "it sends hearts between games instead of healing you"): health is ONE bar across
// both games (combo/ComboSharedHealth.h), so a heart item counts in the game being played, whichever game's item it
// is. Recovery hearts heal now, and pieces / containers / Double Defense add to the shared bar now. Under shared health
// a piece is worth the same whichever game tallies it. Without this the other game's heart went into its dormant save:
// a recovery heart healed nobody, and a piece only counted after crossing over. Returns the active game's name for the
// item, or nullptr when it is not a heart item (or the target already is the active game).
static const char* CrossHeartForActiveGame(int targetGame, int activeGame, const char* itemName) {
    if (!itemName || (targetGame == activeGame) || (activeGame != 0 && activeGame != 1)) {
        return nullptr;
    }
    const std::string n = itemName;
    if (n == "Recovery Heart" || n == "Heart Container" || n == "Double Defense") {
        return itemName; // same name in both games' item tables
    }
    // Owner 2026-11-14: "that heart ruling should go for magic pickups too". The meter is shared as well, so MM's
    // magic refills fill it where you are (OOT's grant takes these two names as its own magic jars).
    if (targetGame == 1 && activeGame == 0 && (n == "Small Magic Refill" || n == "Large Magic Refill")) {
        return itemName;
    }
    if (targetGame == 1 && n == "Heart Piece") {
        return "Piece of Heart"; // MM RI_HEART_PIECE -> OOT RG_PIECE_OF_HEART
    }
    if (targetGame == 0 && (n == "Piece of Heart" || n == "Piece of Heart (WINNER)")) {
        return "Heart Piece"; // OOT RG_PIECE_OF_HEART / RG_TREASURE_GAME_HEART -> MM RI_HEART_PIECE
    }
    return nullptr;
}

// Shared consumables (combo/ComboSharedHealth.h): an ammo refill found for the other game fills the bag of the game
// being played, as hearts do. OOT names them "Bombs (10)", MM "10 Bombs". -1 = not an ammo refill.
typedef int (*FnAmmoAdd)(int kind, int count);
static FnAmmoAdd SOH_ComboAmmoAdd = nullptr, MM_ComboAmmoAdd = nullptr;
static int CrossAmmoRefill(const char* itemName, int* count) {
    static const std::array<std::pair<const char*, int>, 7> kWords = { { { "Arrows", 0 },
                                                                         { "Bombs", 1 },
                                                                         { "Bombchus", 2 },
                                                                         { "Deku Stick", 3 },
                                                                         { "Deku Sticks", 3 },
                                                                         { "Deku Nuts", 4 },
                                                                         { "Magic Beans", 5 } } };
    if (!itemName) {
        return -1;
    }
    const std::string n = itemName;
    for (const auto& [word, kind] : kWords) {
        int c = 0;
        char tail = 0;
        // OOT: "<word> (<n>)"
        if ((n.rfind(std::string(word) + " (", 0) == 0) &&
            (std::sscanf(n.c_str() + std::strlen(word) + 2, "%d%c", &c, &tail) == 2) && (tail == ')') &&
            (n.back() == ')') && (c > 0)) {
            *count = c;
            return kind;
        }
        // MM: "<n> <word>"
        char rest[64] = {};
        if ((std::sscanf(n.c_str(), "%d %63[^\n]", &c, rest) == 2) && (std::string(rest) == word) && (c > 0)) {
            *count = c;
            return kind;
        }
    }
    return -1;
}

static void DeliverCrossItem(int targetGame, const char* itemName, const char* srcCheckName) {
    if (ComboRando::ComboGamesSolo(g_comboGames)) {
        ComboLog::Info() << "[ComboShip] cross item '" << (itemName ? itemName : "")
                         << "' refused: this seed is one game only";
        return;
    }
    if (srcCheckName && srcCheckName[0] != '\0') {
        std::lock_guard<std::mutex> lock(sAppliedCrossChecksMutex);
        if (!sAppliedCrossChecks.insert(srcCheckName).second) {
            return; // already delivered for this check
        }
    }
    if (Combo_SharedHealthOn()) {
        const int activeGame = ComboAnchor::sActiveGame.load();
        if (const char* here = CrossHeartForActiveGame(targetGame, activeGame, itemName)) {
            ComboLog::Info() << "[ComboShip] cross heart: '" << itemName << "' for " << (targetGame == 1 ? "MM" : "OOT")
                             << " counts here as '" << here << "' in " << (activeGame == 1 ? "MM" : "OOT");
            targetGame = activeGame;
            itemName = here;
        }
        int count = 0;
        const int kind = CrossAmmoRefill(itemName, &count);
        FnAmmoAdd add = (activeGame == 1) ? MM_ComboAmmoAdd : SOH_ComboAmmoAdd;
        if ((kind >= 0) && (targetGame != activeGame) && (activeGame == 0 || activeGame == 1) && (add != nullptr) &&
            (add(kind, count) != 0)) {
            ComboLog::Info() << "[ComboShip] cross ammo: '" << itemName << "' for " << (targetGame == 1 ? "MM" : "OOT")
                             << " fills the shared bag here in " << (activeGame == 1 ? "MM" : "OOT");
            return;
        }
    }
    if (targetGame == 1) {
        if (MM_GrantCrossItem)
            MM_GrantCrossItem(itemName);
    } else {
        if (SOH_GrantCrossItem)
            SOH_GrantCrossItem(itemName);
    }
    // ComboShip (#136): the grant's own poke carries the TARGET game's fileNum, which is unbound (0xFF)
    // whenever that game is dormant, so it gets dropped. Re-poke here — the single choke point every
    // cross-grant (local collection in either game, Anchor receive, resync backfill) passes through —
    // with the launcher's loaded slot. Latched in Combo_OnTriforceProgress, so extra pokes are free.
    if (itemName && ComboRando::CwIsTriforcePiece((ComboRando::GameId)targetGame, itemName)) {
        Combo_OnTriforceProgress(targetGame, g_comboCompletionSlot);
    }
}

// The dormant sibling's resident save is the loaded slot's only in a rando slot that plays both games, with the MM
// save loaded from that same slot. Anywhere else (a vanilla slot, a one-game seed, MM's save left over from another
// slot) a teammate's state would be applied to a save that is not this playthrough's.
static bool DormantSiblingHoldsLoadedSlot() {
    return !g_activeMode.IsVanilla() && !ComboRando::ComboGamesSolo(g_comboGames) && g_comboCompletionSlot >= 0 &&
           g_MmSaveInMemorySlot == g_comboCompletionSlot;
}

// ---- Archipelago: the launcher's half of the online client (combo/net/ComboArchipelago.h) ----
//
// One connection for the whole launcher. It syncs the loaded file when that file is an Archipelago file (its container
// has combo.archipelago) and the connection was made for the same slot and room. Checks are read from both games'
// obtained lists (Combo_SOH_GetObtainedChecks, Combo_MM_GetObtainedChecks) and sent as the difference from what the
// server holds; items come in the server's order and are granted through DeliverCrossItem, which also reaches the
// dormant game. items_handling is 0b101: the file's own items are granted by its own pickups, so the server sends only
// what other players found and the start inventory.

// The loaded file's record, read when its slot loads and kept current as items are given. Own mutex; take
// g_containerMutex first when both are needed.
static std::mutex g_apRecordMutex;
static ComboRando::ApFileRecord g_apRecord;
static int g_apRecordSlot = -1;         // the slot the record is of, -1 when the loaded file is not an Archipelago file
static std::string g_apSessionPassword; // memory only: never saved anywhere
static std::mutex g_apPasswordMutex;

typedef const char* (*FnGetObtainedChecks)(void);
static FnGetObtainedChecks SOH_GetObtainedChecks = nullptr;
static FnGetObtainedChecks MM_GetObtainedChecks = nullptr;
typedef void (*FnSetAnchorEnabled)(int);
static FnSetAnchorEnabled SOH_Anchor_SetEnabled = nullptr;

static bool Combo_ApFileLoaded() {
    std::lock_guard<std::mutex> lock(g_apRecordMutex);
    return g_apRecordSlot >= 0;
}

// The played game is in play, the file's slot is loaded and the other game's save of that slot is resident.
static bool Combo_ApReady() {
    if (!ComboIsValidSlot(g_comboCompletionSlot) || !DormantSiblingHoldsLoadedSlot())
        return false;
    const ComboDiscordGetStateFn playedState =
        ComboAnchor::sActiveGame.load() == 1 ? MM_DiscordGetState : SOH_DiscordGetState;
    ComboDiscordGameState played;
    return playedState != nullptr && playedState(&played, 1) != 0 && played.inPlay != 0;
}

static std::string Combo_ApConsoleConnect(const std::string& address, const std::string& password);
static void Combo_ApMenuDisconnect();

// One game's part of a catch-up: its checks named by the game's own names. A game that cannot take them (no rando save
// for the slot, or an older build without the export) leaves the result not done.
static void Combo_ApCatchUpGame(FnReleaseNamedChecks take, const std::vector<std::string>& checkNames,
                                ComboApSync::CatchUpResult& total) {
    if (checkNames.empty())
        return;
    int itemsGiven = 0;
    const int marked = take != nullptr
                           ? take(nlohmann::json(checkNames).dump().c_str(), g_comboCompletionSlot, &itemsGiven)
                           : ComboRelease::kCannotRelease;
    if (marked == ComboRelease::kCannotRelease) {
        total.done = false;
        return;
    }
    total.checks += marked;
    total.items += itemsGiven;
}

class LauncherApGame final : public ComboArchipelago::GameLayer {
  public:
    ComboArchipelago::SaveRecord LoadedRecord() override {
        std::lock_guard<std::mutex> lock(g_apRecordMutex);
        ComboArchipelago::SaveRecord record;
        record.valid = g_apRecordSlot >= 0 && g_apRecordSlot == g_comboCompletionSlot;
        record.fileKey = g_apRecordSlot;
        record.slotName = g_apRecord.slotName;
        record.seedName = g_apRecord.seedName;
        record.receivedIndex = g_apRecord.receivedIndex;
        return record;
    }

    bool Ready() override {
        return Combo_ApReady();
    }

    std::vector<std::string> ObtainedLocations() override {
        const char* oot = SOH_GetObtainedChecks ? SOH_GetObtainedChecks() : nullptr;
        const std::string ootChecks = oot ? oot : "[]"; // copied: each game's list is a buffer of its own
        const char* mm = MM_GetObtainedChecks ? MM_GetObtainedChecks() : nullptr;
        return ComboRando::ApSentLocations(ootChecks, mm ? mm : "[]");
    }

    bool GoalReached() override {
        return g_comboTriforceDone || ComboBossesComplete(g_comboCompletion);
    }

    // Both games' saves are written once, when the catch-up is done. Items of the other game go through the cross-game
    // delivery, as for a pickup, and the Shared Items tiers are reconciled afterwards.
    ComboApSync::CatchUpResult CatchUp(const std::vector<std::string>& locations) override try {
        const ComboApSync::LocationsByGame split = ComboApSync::SplitLocationsByGame(locations);
        ComboApSync::CatchUpResult result;
        result.done = true;
        {
            const SaveBatchGuard ootSaves(SOH_ComboSaveBatchBegin, SOH_ComboSaveBatchEnd);
            const SaveBatchGuard mmSaves(MM_ComboSaveBatchBegin, MM_ComboSaveBatchEnd);
            Combo_ApCatchUpGame(SOH_ReleaseNamedChecks, split.oot, result);
            Combo_ApCatchUpGame(MM_ReleaseNamedChecks, split.mm, result);
        }
        if (result.checks > 0)
            g_sharedReconcilePending = true;
        return result;
    } catch (const std::exception& e) {
        ComboLog::Error() << "[ComboShip] Archipelago: catching up threw: " << e.what();
        return {};
    } catch (...) {
        ComboLog::Error() << "[ComboShip] Archipelago: catching up threw a non-std exception";
        return {};
    }

    // The grants and the new count are saved together: both games write their saves once when the batch closes, and the
    // container the count lives in is the same one those writes carry.
    bool GrantBatch(const std::vector<ComboArchipelago::Grant>& grants, int newReceivedIndex) override try {
        const int slot = g_comboCompletionSlot;
        {
            const SaveBatchGuard ootSaves(SOH_ComboSaveBatchBegin, SOH_ComboSaveBatchEnd);
            const SaveBatchGuard mmSaves(MM_ComboSaveBatchBegin, MM_ComboSaveBatchEnd);
            for (const ComboArchipelago::Grant& grant : grants)
                DeliverCrossItem(static_cast<int>(grant.game), grant.nativeName.c_str(), "");
            std::lock_guard<std::mutex> container(g_containerMutex);
            ComboRando::ApStoreReceivedIndex(LoadOrCreateContainer(slot)["combo"], newReceivedIndex);
            FlushContainer(slot);
        }
        std::lock_guard<std::mutex> lock(g_apRecordMutex);
        g_apRecord.receivedIndex = newReceivedIndex;
        return true;
    } catch (const std::exception& e) {
        ComboLog::Error() << "[ComboShip] Archipelago: giving items threw: " << e.what();
        return false;
    } catch (...) {
        ComboLog::Error() << "[ComboShip] Archipelago: giving items threw a non-std exception";
        return false;
    }

    void Toast(const ComboApSync::ToastText& toast) override {
        ComboAnchor::Toast(toast.prefix.c_str(), toast.message.c_str(), toast.suffix.c_str(), nullptr);
    }

    std::string ConsoleConnect(const std::string& address, const std::string& password) override {
        return Combo_ApConsoleConnect(address, password);
    }

    void ConsoleDisconnect() override {
        Combo_ApMenuDisconnect();
    }

    void Log(ComboArchipelago::LogLevel level, const std::string& line) override {
        switch (level) {
            case ComboArchipelago::LogLevel::kError:
                ComboLog::Error() << line;
                break;
            case ComboArchipelago::LogLevel::kWarn:
                ComboLog::Warn() << line;
                break;
            case ComboArchipelago::LogLevel::kInfo:
                ComboLog::Info() << line;
                break;
        }
    }
};

static LauncherApGame g_apGame;
static std::atomic<ComboArchipelago::Client*> g_apClient{ nullptr };
static std::unique_ptr<ComboArchipelago::Client> g_apClientOwner;
static std::mutex g_apClientCreateMutex;
static std::mutex g_apTickMutex;

// The CA roots shipped for wss:// (combo/net/ComboApTls.h): beside the exe, or in a macOS app's Resources folder.
// Empty when they are not there; the system's roots are then all there is.
static std::string Combo_ApBundledRootsPath() {
    constexpr const char* kFileName = "cacert.pem";
    const std::filesystem::path exeDir = ComboExeDir();
    std::error_code ec;
    for (const std::filesystem::path& candidate :
         { exeDir / kFileName, exeDir.parent_path() / "Resources" / kFileName }) {
        if (!exeDir.empty() && std::filesystem::is_regular_file(candidate, ec)) {
            return candidate.string();
        }
    }
    return {};
}

// The client is created when the first Archipelago file loads, so a launcher that never sees one runs no thread.
static ComboArchipelago::Client& Combo_ApClient() {
    std::lock_guard<std::mutex> lock(g_apClientCreateMutex);
    if (g_apClientOwner == nullptr) {
        ComboArchipelago::Config config;
        config.cacheDirectory = (ComboRando::DataDir() / "archipelago").string();
        config.certStorePath = Combo_ApBundledRootsPath();
        g_apClientOwner = std::make_unique<ComboArchipelago::Client>(g_apGame, config);
        g_apClient.store(g_apClientOwner.get());
    }
    return *g_apClientOwner;
}

static void Combo_ApTick() {
    ComboArchipelago::Client* client = g_apClient.load();
    if (client == nullptr)
        return;
    std::unique_lock<std::mutex> lock(g_apTickMutex, std::try_to_lock);
    if (lock.owns_lock())
        client->Tick();
}

// Called with g_containerMutex held when a slot loads: `combo` is that slot's combo block.
static void Combo_ApRefreshRecord(int slot, const nlohmann::json& combo) {
    const ComboRando::ApFileRecord record = ComboRando::ApFileRecordOf(combo);
    std::lock_guard<std::mutex> lock(g_apRecordMutex);
    g_apRecord = record;
    g_apRecordSlot = record.valid ? slot : -1;
}

static ComboArchipelago::Target Combo_ApTargetOf(const ComboRando::ApFileRecord& record, const std::string& password) {
    return { record.server, record.connectSlot, password, record.seedName };
}

// A file loaded: an Archipelago file turns Anchor co-op off and reconnects to the server it was last connected to; any
// other file closes the connection.
static void Combo_ApOnFileLoaded() {
    ComboRando::ApFileRecord record;
    {
        std::lock_guard<std::mutex> lock(g_apRecordMutex);
        if (g_apRecordSlot >= 0)
            record = g_apRecord;
    }
    if (!record.valid) {
        if (ComboArchipelago::Client* client = g_apClient.load())
            client->Disconnect();
        return;
    }
    if (ComboAnchor::sEnabled && SOH_Anchor_SetEnabled) {
        SOH_Anchor_SetEnabled(0);
        ComboAnchor::Toast("Co-op", "is off in Archipelago files", "", nullptr);
        ComboLog::Info() << "[ComboShip] Archipelago file loaded: Anchor co-op switched off";
    }
    ComboArchipelago::Client& client = Combo_ApClient();
    if (!record.autoConnect || record.server.empty())
        return;
    std::string password;
    {
        std::lock_guard<std::mutex> lock(g_apPasswordMutex);
        password = g_apSessionPassword;
    }
    const ComboArchipelago::Target wanted = Combo_ApTargetOf(record, password);
    const ComboArchipelago::Target current = client.GetTarget();
    const std::string wantedServer =
        ComboApSync::NormalizeServerAddress(wanted.server, ComboArchipelago::Client::TlsAvailable());
    const bool alreadyConnecting = client.GetStatus().phase != ComboArchipelago::Phase::kOff &&
                                   current.slotName == wanted.slotName && current.seedName == wanted.seedName &&
                                   current.server == wantedServer;
    if (!alreadyConnecting)
        client.Connect(wanted);
}

static void Combo_ApMenuGetState(ComboApMenuState* out) {
    if (out == nullptr)
        return;
    *out = ComboApMenuState{};
    ComboRando::ApFileRecord record;
    {
        std::lock_guard<std::mutex> lock(g_apRecordMutex);
        if (g_apRecordSlot >= 0)
            record = g_apRecord;
    }
    out->fileLoaded = record.valid ? 1 : 0;
    out->tlsAvailable = ComboArchipelago::Client::TlsAvailable() ? 1 : 0;
    snprintf(out->server, sizeof(out->server), "%s", record.server.c_str());
    snprintf(out->slot, sizeof(out->slot), "%s", record.connectSlot.c_str());
    snprintf(out->fileSlot, sizeof(out->fileSlot), "%s", record.slotName.c_str());
    ComboArchipelago::Client* client = g_apClient.load();
    if (client == nullptr)
        return;
    const ComboArchipelago::Status status = client->GetStatus();
    out->phase = static_cast<int32_t>(status.phase);
    out->receivedIndex = status.receivedIndex;
    out->itemsWaiting = status.itemsWaiting;
    out->checksKnown = status.checksKnown;
    out->checksUnmapped = status.checksUnmapped;
    snprintf(out->status, sizeof(out->status), "%s", status.text.c_str());
}

// Saves what the player entered with the file, then connects. The password stays in memory.
static void Combo_ApMenuConnect(const char* server, const char* slot, const char* password) {
    if (server == nullptr || slot == nullptr)
        return;
    int fileSlot = -1;
    ComboRando::ApFileRecord record;
    {
        std::lock_guard<std::mutex> lock(g_apRecordMutex);
        fileSlot = g_apRecordSlot;
        record = g_apRecord;
    }
    if (fileSlot < 0 || !record.valid)
        return;
    record.server = ComboApSync::TrimmedAddress(server);
    record.connectSlot = ComboApSync::TrimmedAddress(slot);
    record.autoConnect = true;
    {
        std::lock_guard<std::mutex> container(g_containerMutex);
        ComboRando::ApStoreConnection(LoadOrCreateContainer(fileSlot)["combo"], record.server, record.connectSlot,
                                      true);
        FlushContainer(fileSlot);
    }
    {
        std::lock_guard<std::mutex> lock(g_apRecordMutex);
        g_apRecord.server = record.server;
        g_apRecord.connectSlot = record.connectSlot;
        g_apRecord.autoConnect = true;
    }
    const std::string pass = password ? password : "";
    {
        std::lock_guard<std::mutex> lock(g_apPasswordMutex);
        g_apSessionPassword = pass;
    }
    Combo_ApClient().Connect(Combo_ApTargetOf(record, pass));
}

static void Combo_ApMenuDisconnect() {
    int fileSlot = -1;
    ComboRando::ApFileRecord record;
    {
        std::lock_guard<std::mutex> lock(g_apRecordMutex);
        fileSlot = g_apRecordSlot;
        record = g_apRecord;
    }
    if (ComboArchipelago::Client* client = g_apClient.load())
        client->Disconnect();
    if (fileSlot < 0)
        return;
    {
        std::lock_guard<std::mutex> container(g_containerMutex);
        ComboRando::ApStoreConnection(LoadOrCreateContainer(fileSlot)["combo"], record.server, record.connectSlot,
                                      false);
        FlushContainer(fileSlot);
    }
    std::lock_guard<std::mutex> lock(g_apRecordMutex);
    g_apRecord.autoConnect = false;
}

// The console's /connect: the file's saved server unless an address is given, the file's slot, and the password given
// here or the one typed in the menu this session.
static std::string Combo_ApConsoleConnect(const std::string& address, const std::string& password) {
    ComboRando::ApFileRecord record;
    {
        std::lock_guard<std::mutex> lock(g_apRecordMutex);
        if (g_apRecordSlot >= 0)
            record = g_apRecord;
    }
    if (!record.valid)
        return "No Archipelago file is loaded.";
    const std::string server = address.empty() ? record.server : address;
    if (server.empty())
        return "No server is saved with this file: use /connect <address>.";
    std::string pass = password;
    if (pass.empty()) {
        std::lock_guard<std::mutex> lock(g_apPasswordMutex);
        pass = g_apSessionPassword;
    }
    const std::string slot = record.connectSlot.empty() ? record.slotName : record.connectSlot;
    Combo_ApMenuConnect(server.c_str(), slot.c_str(), pass.c_str());
    return "";
}

static uint64_t Combo_ApConsoleRevision() {
    ComboArchipelago::Client* client = g_apClient.load();
    return client != nullptr ? client->Console().Revision() : 0;
}

static int32_t Combo_ApConsoleVisit(uint64_t afterSequence, ComboApConsoleVisitFn visit, void* user) {
    ComboArchipelago::Client* client = g_apClient.load();
    if (client == nullptr || visit == nullptr)
        return 0;
    const bool dropped =
        client->Console().Visit(afterSequence, [&](uint64_t sequence, const ComboApConsole::Line& line) {
            std::vector<ComboApConsoleSpan> spans;
            spans.reserve(line.spans.size());
            for (const ComboApConsole::Span& span : line.spans)
                spans.push_back({ span.color, span.text.c_str() });
            const ComboApConsoleLine out = { sequence, static_cast<int32_t>(spans.size()), spans.data() };
            visit(user, &out);
        });
    return dropped ? 1 : 0;
}

static void Combo_ApConsoleSubmit(const char* text) {
    ComboArchipelago::Client* client = g_apClient.load();
    if (client != nullptr && text != nullptr)
        client->SubmitInput(text);
}

static void Combo_ApConsoleClear() {
    if (ComboArchipelago::Client* client = g_apClient.load())
        client->Console().Clear();
}

static uint64_t Combo_ApHintsRevision() {
    ComboArchipelago::Client* client = g_apClient.load();
    return client != nullptr ? client->Hints().Revision() : 0;
}

static void Combo_ApHintsVisit(ComboApHintVisitFn visit, void* user) {
    ComboArchipelago::Client* client = g_apClient.load();
    if (client == nullptr || visit == nullptr)
        return;
    for (const ComboApHints::Hint& hint : client->Hints().Snapshot()) {
        const ComboApHints::Sentence sentence = ComboApHints::MakeSentence(hint);
        const ComboApHintRow row = { hint.found ? 1 : 0,          hint.status,
                                     hint.receiverIsSelf ? 1 : 0, hint.finderIsSelf ? 1 : 0,
                                     sentence.subject.c_str(),    sentence.place.c_str() };
        visit(user, &row);
    }
}

static_assert(static_cast<int>(ComboArchipelago::Phase::kOff) == COMBO_AP_PHASE_OFF &&
              static_cast<int>(ComboArchipelago::Phase::kConnecting) == COMBO_AP_PHASE_CONNECTING &&
              static_cast<int>(ComboArchipelago::Phase::kConnected) == COMBO_AP_PHASE_CONNECTED &&
              static_cast<int>(ComboArchipelago::Phase::kRefused) == COMBO_AP_PHASE_REFUSED &&
              static_cast<int>(ComboArchipelago::Phase::kWrongRoom) == COMBO_AP_PHASE_WRONG_ROOM);
static ComboApMenuApi g_apMenuApi = { Combo_ApMenuGetState,    Combo_ApMenuConnect,   Combo_ApMenuDisconnect,
                                      Combo_ApConsoleRevision, Combo_ApConsoleVisit,  Combo_ApConsoleSubmit,
                                      Combo_ApConsoleClear,    Combo_ApHintsRevision, Combo_ApHintsVisit };
typedef void (*FnComboUISetArchipelagoApi)(const ComboApMenuApi*);
static FnComboUISetArchipelagoApi ComboUI_SetArchipelagoApi = nullptr;

// A6: invoked each frame BY the active game (via the registered pump seam). Applies queued
// save-affecting co-op packets to the DORMANT game on the caller's (game) thread, so a teammate's
// collection registers in the dormant game's save live instead of only on next entry.
static void PumpDormant() {
    // Connect/disconnect reactions (handshake, hook re-registration, on-connect resync) run here, on
    // the game thread, never on the receive thread.
    ComboAnchor::SyncLinkOnGameThread();
    const bool applies = DormantSiblingHoldsLoadedSlot();
    if (ComboAnchor::sActiveGame.load() == 1) {
        FnVoidArgless dormantOot = applies ? SOH_Anchor_PumpDormant : SOH_Anchor_DiscardDormant;
        if (dormantOot)
            dormantOot(); // MM foreground -> apply to dormant OOT, or drop what is queued for it
    } else {
        FnVoidArgless dormantMm = applies ? MM_Anchor_PumpDormant : MM_Anchor_DiscardDormant;
        if (dormantMm)
            dormantMm(); // OOT foreground -> apply to dormant MM, or drop what is queued for it
    }
}

// Network-receive idempotency: mark the SOURCE check obtained in the source game so this client
// won't later physically collect the same check and double-deliver. Save-only; persists.
static void MarkForeignObtained(int srcGame, const char* checkName) {
    if (srcGame == 1) {
        if (MM_MarkForeignObtained)
            MM_MarkForeignObtained(checkName);
    } else {
        if (SOH_MarkForeignObtained)
            SOH_MarkForeignObtained(checkName);
    }
}

// Per-slot completion lives in the merged container's combo.completion object. Works in non-rando
// play too. Read on save-load, rewritten on each final-boss kill.
static void LoadComboCompletion(int slot) {
    g_comboCompletion[0] = g_comboCompletion[1] = false;
    g_comboReleased[0] = g_comboReleased[1] = false;
    g_releasePending[0] = g_releasePending[1] = false;
    g_releaseBothPending = false;
    g_collectPending[0] = g_collectPending[1] = false;
    g_comboCompletionSlot = slot;
    g_comboTriforceDone = false;
    g_goalHunt = false;
    g_goalRequired = 0;
    g_goalTotal = -1;
    g_startingGameMM = false;
    g_sharedMask = 0;
    g_unifiedInventory = false;
    g_comboGames = ComboRando::COMBO_GAMES_BOTH;
    g_lostWoodsLink = false;
    g_activeMode = ComboRando::ComboMode{};
    // A slot with no baked seed (vanilla) must not keep the previous slot's co-op scope or its seen packets.
    g_loadedMasterSeed.store(0);
    ComboAnchor::ResetSeenPacketIds();
    ComboAnchor::DropSeedlessOutbox();
    if (SOH_Anchor_DiscardDormant)
        SOH_Anchor_DiscardDormant();
    if (MM_Anchor_DiscardDormant)
        MM_Anchor_DiscardDormant();
    if (MM_SetComboSharedItems)
        MM_SetComboSharedItems(0); // clear before the slot read below re-pushes the loaded value (or stays 0)
    {
        std::lock_guard<std::mutex> lk(g_containerMutex);
        auto& c = LoadOrCreateContainer(slot);
        auto combo = c.value("combo", nlohmann::json::object());
        auto comp = combo.value("completion", nlohmann::json::object());
        g_comboCompletion[0] = comp.value("oot", false);
        g_comboCompletion[1] = comp.value("mm", false);
        g_comboTriforceDone = comp.value("triforce", false);
        const auto released = combo.value(ComboRelease::kReleasedContainerKey, nlohmann::json::object());
        g_comboReleased[0] = released.value(ComboRando::GameIdToKey(ComboRando::GAME_OOT), false);
        g_comboReleased[1] = released.value(ComboRando::GameIdToKey(ComboRando::GAME_MM), false);
        g_collectPending[0] = g_comboReleased[0];
        g_collectPending[1] = g_comboReleased[1];
        // The goal is seed-bound: it rides the slot's baked combo.rando, not the live menu CVars.
        auto rando = combo.value("rando", nlohmann::json::object());
        auto goal = rando.value("goal", nlohmann::json::object());
        g_goalHunt = goal.value("type", std::string("bosses")) == "triforceHunt";
        g_goalRequired = g_goalHunt ? goal.value("requiredPieces", 0) : 0;
        g_goalTotal = goal.value("totalPieces", -1); // absent on seeds made before the combined total
        // Same for the starting game (#135) — old seeds have no field and started in OOT.
        g_startingGameMM = rando.value("startingGame", std::string("OOT")) == "MM";
        // Shared Items: absent key = mask 0 = feature off (old seeds unaffected).
        g_sharedMask = ComboRando::SharedMaskFromKeys(rando.value("sharedItems", nlohmann::json::array()));
        g_unifiedInventory = rando.value("unifiedInventory", false);
        // Games: absent = combo (every seed before the setting). A vanilla slot has no seed and plays its mode's game.
        g_activeMode = ComboRando::ComboMode::FromJson(combo.value(ComboRando::kComboModeKey, nlohmann::json()));
        const std::string seedGames = rando.value("games", std::string("ootmm"));
        g_comboGames = g_activeMode.IsVanilla() ? g_activeMode.game : ComboRando::ComboGamesFromKey(seedGames);
        // Lost Woods link: absent = a seed made before it was a setting, played with it on. A one-game slot has none.
        g_lostWoodsLink =
            !ComboRando::ComboGamesSolo(g_comboGames) &&
            rando.value(ComboRando::LostWoodsLink::kSeedKey, ComboRando::LostWoodsLink::kPlayedWhenSeedLacksKey);
        g_loadedMasterSeed.store(rando.value("masterSeed", 0u)); // co-op outbox scope
        Combo_ApRefreshRecord(slot, combo);
        // A back-to-back slot has no seed: its link always exists, and the cross gate decides when it is open.
        if (g_activeMode.IsBackToBack())
            g_lostWoodsLink = true;
    }
    Combo_ApOnFileLoaded(); // outside the container lock: it may save the file's connection
    // Push outside the container lock — the DLL setters must never re-enter the sidecar.
    PushComboGames(g_comboGames);
    Combo_PushLostWoodsLink(g_lostWoodsLink);
    Combo_PushCrossGate(Combo_CrossGateMask());
    Combo_PushBackToBackOptions(g_activeMode.IsBackToBack() ? g_activeMode.options : 0);
    if (MM_SetComboVanillaSlot)
        MM_SetComboVanillaSlot(g_activeMode.HasVanillaMmSave() ? 1 : 0);
    if (SOH_SetComboGoal)
        SOH_SetComboGoal(g_goalHunt ? 1 : 0, g_goalRequired, ComboRando::CwOotPieces(g_goalTotal, g_comboGames));
    if (MM_SetComboGoal)
        MM_SetComboGoal(g_goalHunt ? 1 : 0, g_goalRequired, ComboRando::CwMmPieces(g_goalTotal, g_comboGames));
    if (SOH_SetComboStartingGame)
        SOH_SetComboStartingGame(g_startingGameMM ? 1 : 0);
    if (SOH_SetComboSharedItems)
        SOH_SetComboSharedItems(g_sharedMask);
    if (MM_SetComboSharedItems)
        MM_SetComboSharedItems(g_sharedMask);
    if (SOH_SetComboUnifiedInventory)
        SOH_SetComboUnifiedInventory(g_unifiedInventory ? 1 : 0);
    if (ComboUI_SetComboComplete)
        ComboUI_SetComboComplete(ComboBossesComplete(g_comboCompletion) ? 1 : 0);
}

// Generation pushes the MENU goal into both DLLs. If a slot is loaded, put its own (seed-bound) goal
// back afterwards so the DLL-side globals keep describing the loaded seed.
static void RestoreLoadedSlotGoal() {
    if (g_comboCompletionSlot < 0)
        return;
    PushComboGames(g_comboGames);
    Combo_PushLostWoodsLink(g_lostWoodsLink);
    if (SOH_SetComboGoal)
        SOH_SetComboGoal(g_goalHunt ? 1 : 0, g_goalRequired, ComboRando::CwOotPieces(g_goalTotal, g_comboGames));
    if (MM_SetComboGoal)
        MM_SetComboGoal(g_goalHunt ? 1 : 0, g_goalRequired, ComboRando::CwMmPieces(g_goalTotal, g_comboGames));
    if (SOH_SetComboStartingGame)
        SOH_SetComboStartingGame(g_startingGameMM ? 1 : 0);
    if (SOH_SetComboSharedItems)
        SOH_SetComboSharedItems(g_sharedMask);
    if (MM_SetComboSharedItems)
        MM_SetComboSharedItems(g_sharedMask);
    if (SOH_SetComboUnifiedInventory)
        SOH_SetComboUnifiedInventory(g_unifiedInventory ? 1 : 0);
}

static void SaveComboCompletion(int slot) {
    {
        std::lock_guard<std::mutex> lk(g_containerMutex);
        auto& c = LoadOrCreateContainer(slot);
        c["combo"]["completion"]["oot"] = g_comboCompletion[0];
        c["combo"]["completion"]["mm"] = g_comboCompletion[1];
        c["combo"]["completion"]["triforce"] = g_comboTriforceDone;
        FlushContainer(slot);
    }
    Combo_PushCrossGate(Combo_CrossGateMask());
    // #173: tints the timer overlay's total green. Pushed outside the container lock — comboui must
    // never re-enter the sidecar.
    if (ComboUI_SetComboComplete)
        ComboUI_SetComboComplete(ComboBossesComplete(g_comboCompletion) ? 1 : 0);
}

// ComboShip (#164): push the slot's hints slice + read state into comboui's Hint Tracker. Reads the
// container under the mutex, then calls out with it released (the DLL setters must never re-enter it).
static void Combo_PushHintTrackerData(int slot) {
    if (!ComboUI_SetHintTrackerData)
        return;
    if (!ComboIsValidSlot(slot)) {
        ComboUI_SetHintTrackerData(-1, "", "");
        return;
    }
    std::string hints, read;
    {
        std::lock_guard<std::mutex> lk(g_containerMutex);
        auto& c = LoadOrCreateContainer(slot);
        const auto combo = c.value("combo", nlohmann::json::object());
        hints = combo.value("rando", nlohmann::json::object()).value("hints", nlohmann::json::object()).dump();
        read = combo.value("hintsRead", nlohmann::json::object()).dump();
    }
    ComboUI_SetHintTrackerData(slot, hints.c_str(), read.c_str());
}

// Set-semantics insert into the container's combo.hintsRead[bucket]. Caller holds g_containerMutex.
// matchField (object values only) compares just that member, so a varying sibling — an MM trap check's
// re-rolled disguise text — can't add a duplicate entry per talk. First write wins.
static bool ComboHintsReadInsert(nlohmann::json& c, const char* bucket, const nlohmann::json& value,
                                 const char* matchField) {
    nlohmann::json& arr = c["combo"]["hintsRead"][bucket];
    if (!arr.is_array())
        arr = nlohmann::json::array();
    for (auto& e : arr) {
        if (matchField ? e.value(matchField, std::string()) == value.value(matchField, std::string()) : e == value)
            return false;
    }
    arr.push_back(value);
    return true;
}

// Persist one reveal and re-push the read state. Runs on the reporting game's thread, so the container
// write is mutex-guarded and the comboui push happens after the lock is released.
static void Combo_RecordHintRead(int fileNum, const char* bucket, const nlohmann::json& value,
                                 const char* matchField = nullptr) {
    bool inserted = false;
    {
        std::lock_guard<std::mutex> lk(g_containerMutex);
        auto& c = LoadOrCreateContainer(fileNum);
        inserted = ComboHintsReadInsert(c, bucket, value, matchField);
        if (inserted)
            FlushContainer(fileNum);
    }
    if (inserted)
        Combo_PushHintTrackerData(fileNum);
}

// OOT reported a revealed hint (keyed by the combo checkName it was applied from). OnRandoHintRevealed
// can fire repeatedly per textbox — the set-semantics insert makes that free.
static void Combo_OnOotHintRevealed(int fileNum, const char* comboKey) try {
    if (!ComboIsValidSlot(fileNum) || !comboKey || comboKey[0] == '\0')
        return;
    Combo_RecordHintRead(fileNum, "oot", std::string(comboKey));
} catch (const std::exception& e) {
    ComboLog::Error() << "[ComboShip] Combo_OnOotHintRevealed threw: " << e.what();
} catch (...) { ComboLog::Error() << "[ComboShip] Combo_OnOotHintRevealed threw a non-std exception"; }

// MM reported a revealed hint. kind: 0 = cross gossipPool pick (poolIndex), 1 = native MM stone hint
// (no upfront list, so the tracker shows these as a revealed-only group), 2 = NPC itemLocations hint.
static void Combo_OnMmHintRevealed(int fileNum, int kind, int poolIndex, const char* key, const char* text) try {
    if (!ComboIsValidSlot(fileNum))
        return;
    switch (kind) {
        case 0:
            if (poolIndex >= 0)
                Combo_RecordHintRead(fileNum, "mmPool", poolIndex);
            return;
        case 1:
            if (key && key[0] != '\0')
                Combo_RecordHintRead(fileNum, "mmNative",
                                     nlohmann::json{ { "check", key }, { "text", text ? text : "" } }, "check");
            return;
        case 2:
            if (key && key[0] != '\0')
                Combo_RecordHintRead(fileNum, "mmNpc", std::string(key));
            return;
        default:
            return;
    }
} catch (const std::exception& e) {
    ComboLog::Error() << "[ComboShip] Combo_OnMmHintRevealed threw: " << e.what();
} catch (...) { ComboLog::Error() << "[ComboShip] Combo_OnMmHintRevealed threw a non-std exception"; }

static FnReleaseChecks Combo_ReleaseGiver(int game) {
    if (game == 0)
        return SOH_ReleaseRemainingChecks;
    if (game == 1)
        return MM_ReleaseRemainingChecks;
    return nullptr;
}

// The OTHER game's collector for a release of `game`: it takes `game`'s items out of its own checks. A one-game seed
// has no other game.
static FnReleaseForeignChecks Combo_ReleaseCollector(int game) {
    if (ComboRando::ComboGamesSolo(g_comboGames))
        return nullptr;
    if (game == 0)
        return MM_ReleaseForeignChecks;
    if (game == 1)
        return SOH_ReleaseForeignChecks;
    return nullptr;
}

static void SaveComboReleased(int slot) {
    std::lock_guard<std::mutex> lk(g_containerMutex);
    auto& c = LoadOrCreateContainer(slot);
    auto& released = c["combo"][ComboRelease::kReleasedContainerKey];
    released[ComboRando::GameIdToKey(ComboRando::GAME_OOT)] = g_comboReleased[0];
    released[ComboRando::GameIdToKey(ComboRando::GAME_MM)] = g_comboReleased[1];
    FlushContainer(slot);
}

// Releases a game's uncollected checks to the player, once per slot (combo/ComboRelease.h). The one entry point for a
// per-game boss kill. `game` is being played (GameId convention, 0 = OOT, 1 = MM): its giver runs on this thread, and
// the items for the other game go through the cross-game delivery. In an Archipelago file the checks are marked
// obtained like any other, so the client sends them. The collecting half follows on the next tick
// (Combo_DrainReleaseCollect). Returns how many checks were released, or ComboRelease::kCannotRelease.
static int Combo_ReleaseGameChecks(int game, const char* reason) try {
    const FnReleaseChecks release = Combo_ReleaseGiver(game);
    if (release == nullptr || !ComboIsValidSlot(g_comboCompletionSlot) || g_comboReleased[game] ||
        g_activeMode.IsVanilla())
        return ComboRelease::kCannotRelease;
    int released = ComboRelease::kCannotRelease;
    {
        // Both games' saves are written once, when the release is done (the same order as the shared-items pass).
        const SaveBatchGuard ootSaves(SOH_ComboSaveBatchBegin, SOH_ComboSaveBatchEnd);
        const SaveBatchGuard mmSaves(MM_ComboSaveBatchBegin, MM_ComboSaveBatchEnd);
        released = release();
    }
    if (released == ComboRelease::kCannotRelease)
        return released;
    g_comboReleased[game] = true;
    g_collectPending[game] = true;
    SaveComboReleased(g_comboCompletionSlot);
    ComboLog::Info() << "[ComboShip] Released " << released << " checks of game=" << game
                     << " slot=" << g_comboCompletionSlot << " (" << reason << ")";
    return released;
} catch (const std::exception& e) {
    ComboLog::Error() << "[ComboShip] Combo_ReleaseGameChecks threw: " << e.what();
    return ComboRelease::kCannotRelease;
} catch (...) {
    ComboLog::Error() << "[ComboShip] Combo_ReleaseGameChecks threw a non-std exception";
    return ComboRelease::kCannotRelease;
}

// The "both bosses" release (ComboRelease::Mode::kBothBosses): every remaining check of each game still to release, in
// one go and silent, whichever game is played, and one notification for the lot. Both games' saves are resident (the
// drain waits for MM's). Returns how many checks were released, or ComboRelease::kCannotRelease when none could be.
static int Combo_ReleaseBothGames(const char* reason) try {
    const FnReleaseForeignChecks releaseAll[2] = { SOH_ReleaseAllRemainingChecks, MM_ReleaseAllRemainingChecks };
    if (!ComboIsValidSlot(g_comboCompletionSlot) || g_activeMode.IsVanilla())
        return ComboRelease::kCannotRelease;
    const bool bossBeaten[2] = { g_comboCompletion[0], g_comboCompletion[1] };
    const ComboRelease::Plan plan =
        ComboRelease::PlanRelease(ComboRelease::Mode::kBothBosses, 0, bossBeaten, g_comboReleased, Combo_GamesInSeed());
    int total = 0;
    bool any = false;
    {
        const SaveBatchGuard ootSaves(SOH_ComboSaveBatchBegin, SOH_ComboSaveBatchEnd);
        const SaveBatchGuard mmSaves(MM_ComboSaveBatchBegin, MM_ComboSaveBatchEnd);
        for (int game = 0; game < 2; ++game) {
            if (!plan.release[game] || releaseAll[game] == nullptr)
                continue;
            const int released = releaseAll[game](g_comboCompletionSlot);
            if (released == ComboRelease::kCannotRelease)
                continue;
            total += released;
            any = true;
            g_comboReleased[game] = true;
            g_collectPending[game] = true;
        }
    }
    if (!any)
        return ComboRelease::kCannotRelease;
    SaveComboReleased(g_comboCompletionSlot);
    ComboAnchor::Toast("Released", ComboRelease::ReleasedCount(total).c_str(), "from both games", nullptr);
    ComboLog::Info() << "[ComboShip] Released " << total << " checks of both games slot=" << g_comboCompletionSlot
                     << " (" << reason << ")";
    return total;
} catch (const std::exception& e) {
    ComboLog::Error() << "[ComboShip] Combo_ReleaseBothGames threw: " << e.what();
    return ComboRelease::kCannotRelease;
} catch (...) {
    ComboLog::Error() << "[ComboShip] Combo_ReleaseBothGames threw a non-std exception";
    return ComboRelease::kCannotRelease;
}

// The release is queued, not run: a boss reports its death from inside its own cutscene, and items given there would
// land mid-frame. Per-frame, on the played game's thread (Combo_SharedTick), this runs it between frames, once the
// other game's save is resident to take its half of the items (a one-game seed has no other half).
static void Combo_DrainBossRelease() {
    const int game = ComboAnchor::sActiveGame.load();
    if (game != 0 && game != 1)
        return;
    const bool both = g_releaseBothPending;
    if (!both && !g_releasePending[game])
        return;
    if (g_comboCompletionSlot < 0 ||
        (!ComboRando::ComboGamesSolo(g_comboGames) && g_MmSaveInMemorySlot != g_comboCompletionSlot))
        return;
    if (both) {
        g_releaseBothPending = false;
        Combo_ReleaseBothGames("both final bosses defeated");
        return;
    }
    g_releasePending[game] = false;
    Combo_ReleaseGameChecks(game, "final boss defeated");
}

// The collecting half of a release of `game` (combo/ComboRelease.h): as Archipelago collects a finished world's items,
// the other game's checks that still hold `game`'s items are collected too, so both trackers count every check of the
// released game. Silent. Returns how many checks, or ComboRelease::kCannotRelease.
static int Combo_CollectReleasedGame(int game) try {
    const FnReleaseForeignChecks collect = Combo_ReleaseCollector(game);
    if (collect == nullptr)
        return ComboRelease::kCannotRelease;
    int collected = ComboRelease::kCannotRelease;
    {
        const SaveBatchGuard ootSaves(SOH_ComboSaveBatchBegin, SOH_ComboSaveBatchEnd);
        const SaveBatchGuard mmSaves(MM_ComboSaveBatchBegin, MM_ComboSaveBatchEnd);
        collected = collect(g_comboCompletionSlot);
    }
    if (collected == ComboRelease::kCannotRelease) {
        ComboLog::Warn() << "[ComboShip] Combo_CollectReleasedGame: the other game holds no rando save for slot "
                         << g_comboCompletionSlot << "; its checks holding game=" << game << " items stay uncollected";
        return collected;
    }
    // OOT's save-direct give pokes no Shared Items reconcile.
    if (collected > 0)
        g_sharedReconcilePending = true;
    ComboLog::Info() << "[ComboShip] Collected " << collected << " checks holding game=" << game
                     << " items from the other game, slot=" << g_comboCompletionSlot;
    return collected;
} catch (const std::exception& e) {
    ComboLog::Error() << "[ComboShip] Combo_CollectReleasedGame threw: " << e.what();
    return ComboRelease::kCannotRelease;
} catch (...) {
    ComboLog::Error() << "[ComboShip] Combo_CollectReleasedGame threw a non-std exception";
    return ComboRelease::kCannotRelease;
}

// Per-frame, on the played game's thread (Combo_SharedTick): runs the pending collecting halves once both games' saves
// are resident. A one-game seed has nothing to collect.
static void Combo_DrainReleaseCollect() {
    if (ComboRando::ComboGamesSolo(g_comboGames)) {
        g_collectPending[0] = g_collectPending[1] = false;
        return;
    }
    if (g_comboCompletionSlot < 0 || g_MmSaveInMemorySlot != g_comboCompletionSlot)
        return;
    for (int game = 0; game < 2; ++game) {
        if (g_collectPending[game].exchange(false))
            Combo_CollectReleasedGame(game);
    }
}

// Registered into both games: record THIS game's final-boss kill for its slot and return 1 iff the game plays its full
// ending: BOTH games' bosses are now dead (a solo seed: the played game's), or the slot is a back-to-back one, where
// each game ends with its own credits. game/fileNum use the GameId convention (0=OOT, 1=MM).
static int Combo_OnFinalBossDefeated(int game, int fileNum) {
    if ((game != 0 && game != 1) || !ComboIsValidSlot(fileNum))
        return 0;
    if (fileNum != g_comboCompletionSlot)
        LoadComboCompletion(fileNum);
    // The OOT death cutscene re-enters this every frame during the fade; persist + log only on the
    // first report for this slot so we don't thrash the sidecar. Repeats just return the cached answer.
    if (!g_comboCompletion[game]) {
        g_comboCompletion[game] = true;
        SaveComboCompletion(fileNum);
        ComboLog::Info() << "[ComboShip] Final boss defeated: game=" << game << " slot=" << fileNum
                         << " complete=" << ComboBossesComplete(g_comboCompletion)
                         << " games=" << ComboRando::ComboGamesKey(g_comboGames);
    }
    // Like the completion above, this is reported again on each frame of the fade; a release already made ends it. The
    // record of which bosses are down (combo.completion) and which games are released (combo.released) is the saved
    // container's, so a reload between the two kills changes nothing.
    if (!g_activeMode.IsVanilla() && SOH_ComboReleaseOnBossKillMode) {
        const ComboRelease::Mode mode = ComboRelease::ModeOf(SOH_ComboReleaseOnBossKillMode());
        const ComboRelease::Plan plan =
            ComboRelease::PlanRelease(mode, game, g_comboCompletion, g_comboReleased, Combo_GamesInSeed());
        if (mode == ComboRelease::Mode::kBothBosses && (plan.release[0] || plan.release[1]))
            g_releaseBothPending = true;
        else if (mode == ComboRelease::Mode::kPerGame && plan.release[game])
            g_releasePending[game] = true;
    }
    return (g_activeMode.IsBackToBack() || ComboBossesComplete(g_comboCompletion)) ? 1 : 0;
}

// ComboShip (#136): each game's piece-count getter, handed to the OTHER game so its pickup messages
// and hints can show combined progress.
static int Combo_GetOotTriforceCount() {
    return SOH_GetTriforcePieceCount ? SOH_GetTriforcePieceCount() : 0;
}
static int Combo_GetMmTriforceCount() {
    return MM_GetTriforcePieceCount ? MM_GetTriforcePieceCount() : 0;
}

// ComboShip (teleport songs): MM owl flags for OOT's active slot (-1 if not resident) and owl entrances.
static int Combo_GetMmOwlFlags() {
    if (!MM_GetOwlActivationFlags || g_comboCompletionSlot < 0 || g_MmSaveInMemorySlot != g_comboCompletionSlot)
        return -1;
    return MM_GetOwlActivationFlags();
}
static int Combo_GetMmOwlWarpEntrance(int owlId) {
    return MM_GetOwlWarpEntrance ? MM_GetOwlWarpEntrance(owlId) : -1;
}

// Poked after every Triforce Piece grant (own or dormant) and every Anchor team-state merge: sums both
// games' counters and, on the first crossing, latches completion and rolls the ending. game/fileNum use
// the GameId convention (0 = OOT, 1 = MM). No exception may cross the C-ABI boundary.
static void Combo_OnTriforceProgress(int game, int fileNum) try {
    if ((game != 0 && game != 1) || !ComboIsValidSlot(fileNum))
        return; // Anchor pokes carry fileNum 0xFF at the file-select — no slot, nothing to evaluate
    if (fileNum != g_comboCompletionSlot)
        LoadComboCompletion(fileNum);
    if (!g_goalHunt || g_goalRequired <= 0 || g_comboTriforceDone)
        return;
    const int total = Combo_GetOotTriforceCount() + Combo_GetMmTriforceCount();
    if (total < g_goalRequired)
        return;
    g_comboTriforceDone = true;
    g_comboCompletion[0] = g_comboCompletion[1] = true;
    SaveComboCompletion(fileNum);
    const bool mmActive = ComboAnchor::sActiveGame.load() == 1;
    ComboLog::Info() << "[ComboShip] Triforce Hunt complete: " << total << "/" << g_goalRequired << " slot=" << fileNum
                     << " active=" << (mmActive ? "mm" : "oot");
    if (SOH_TriggerTriforceCredits)
        SOH_TriggerTriforceCredits(mmActive ? 1 : 0);
    if (MM_TriggerTriforceCredits)
        MM_TriggerTriforceCredits(mmActive ? 0 : 1);
} catch (const std::exception& e) {
    ComboLog::Error() << "[ComboShip] Combo_OnTriforceProgress threw: " << e.what();
} catch (...) { ComboLog::Error() << "[ComboShip] Combo_OnTriforceProgress threw a non-std exception"; }

// Shared Items tier reconcile (combo/rando/SharedItems.h). Deferred — never inline, a raise from
// inside the OTHER game's own give lambda would be re-entrant; Combo_SharedTick drains it per frame.
static void Combo_OnSharedChanged(int game, int fileNum) try {
    if ((game != 0 && game != 1) || fileNum == 0xFF)
        return; // Anchor pokes carry fileNum 0xFF at the file-select — no slot, nothing to reconcile
    if (g_sharedReconcileRunning)
        return; // a raise's own give; the reconcile re-arms itself when it moved a tier
    g_sharedReconcilePending = true;
} catch (const std::exception& e) {
    ComboLog::Error() << "[ComboShip] Combo_OnSharedChanged threw: " << e.what();
} catch (...) { ComboLog::Error() << "[ComboShip] Combo_OnSharedChanged threw a non-std exception"; }

// Raises the lower side of every effective family to match the higher. Idempotent (see the
// failure-path invariant in deviations/rando.md); never substitutes junk.
// Only a pass that moved a tier asks for another, to settle what that raise changed elsewhere. A raise that can't land
// moves nothing, so it waits for the next real pickup or load instead of being retried every frame.
static void Combo_SharedReconcileNow() try {
    if (g_sharedMask == 0 || !SOH_GetSharedTier || !MM_GetSharedTier || !SOH_RaiseSharedTier || !MM_RaiseSharedTier)
        return;
    struct RunningGuard {
        ~RunningGuard() {
            g_sharedReconcileRunning = false;
        }
    } runningGuard;
    g_sharedReconcileRunning = true;
    // One save per game for the whole pass, not one per family raised. Destroyed in reverse order, so MM writes
    // first: its write runs on this thread, and OOT's (on OOT's save thread) would hold the container meanwhile.
    const SaveBatchGuard ootSaves(SOH_ComboSaveBatchBegin, SOH_ComboSaveBatchEnd);
    const SaveBatchGuard mmSaves(MM_ComboSaveBatchBegin, MM_ComboSaveBatchEnd);
    bool moved = false;
    for (int i = 0; i < ComboRando::SF_COUNT; ++i) {
        if (!(g_sharedMask & (1u << i)))
            continue;
        const auto& def = ComboRando::SharedFamilyByIndex(i);
        const int o = SOH_GetSharedTier(i);
        const int m = MM_GetSharedTier(i);
        // Pooled families (bottles): each side reports what it FOUND; both hold the sum.
        const int target = def.pooled ? o + m : def.ootToMmOnly ? o : (o > m ? o : m); // one-way: OOT never raised
        if (def.pooled) { // raise = "hold this many"; each side compares against what it HOLDS
            SOH_RaiseSharedTier(i, target);
            MM_RaiseSharedTier(i, target);
            continue;
        }
        if (o < target) {
            SOH_RaiseSharedTier(i, target);
            if (SOH_GetSharedTier(i) != o)
                moved = true;
        }
        if (m < target) {
            MM_RaiseSharedTier(i, target); // MM_RaiseSharedTier clamps to mmTierCap internally
            if (MM_GetSharedTier(i) != m)
                moved = true;
        }
    }
    if (moved)
        g_sharedReconcilePending = true;
} catch (const std::exception& e) {
    ComboLog::Error() << "[ComboShip] Combo_SharedReconcileNow threw: " << e.what();
} catch (...) { ComboLog::Error() << "[ComboShip] Combo_SharedReconcileNow threw a non-std exception"; }

// ---- Discord Rich Presence (combo/discord/, docs/deviations/discord.md) ----
// The game thread takes a snapshot about once a second and hands it to the presence thread, which formats it, sends it
// when it changed (never more than every kMinSendInterval) and keeps the connection to Discord.

static constexpr auto kDiscordSnapshotInterval = std::chrono::seconds(1);
static constexpr int kSecondsPerMinute = 60;

static void Combo_DiscordLog(const std::string& message) {
    ComboLog::Info() << "[ComboShip][Discord] " << message;
}

static ComboDiscord::DiscordPresence g_discord(ComboDiscord::kApplicationId, COMBO_SHIP2SHIP_VERSION, Combo_DiscordLog);

// Whether the game not being played holds this slot's save, so its play time and checks belong to the same run. A one
// game seed or a vanilla slot has no other half. OOT's save stays in memory while MM is played.
static bool Combo_OtherGameHoldsSlot(bool playingMm) {
    if (ComboRando::ComboGamesSolo(g_comboGames))
        return false;
    if (playingMm)
        return true;
    return g_comboCompletionSlot >= 0 && g_MmSaveInMemorySlot == g_comboCompletionSlot;
}

// Adds the other game's play time and check count to the played game's, so a combo run reads as one.
static void Combo_DiscordAddOtherGame(bool playingMm, const ComboDiscordGameState& played,
                                      ComboDiscord::PresenceState* state) {
    int64_t playSeconds = played.playSeconds;
    ComboDiscordGameState other;
    const ComboDiscordGetStateFn otherState = playingMm ? SOH_DiscordGetState : MM_DiscordGetState;
    if (otherState != nullptr && Combo_OtherGameHoldsSlot(playingMm) && otherState(&other, 0) != 0) {
        playSeconds += other.playSeconds;
        if (played.checksGotten >= 0 && other.checksGotten >= 0) {
            state->checksGotten += other.checksGotten;
            state->checksTotal += other.checksTotal;
        }
    }
    state->playMinutes = playSeconds / kSecondsPerMinute;
}

static ComboDiscord::PresenceState Combo_DiscordState() {
    ComboDiscord::PresenceState state;
    const bool playingMm = ComboAnchor::sActiveGame.load() == 1;
    state.game = playingMm ? ComboDiscord::Game::kMm : ComboDiscord::Game::kOot;
    state.mode = ComboDiscord::ModeLabel(g_activeMode);

    const ComboDiscordGetStateFn playedState = playingMm ? MM_DiscordGetState : SOH_DiscordGetState;
    ComboDiscordGameState played;
    if (playedState == nullptr || playedState(&played, 1) == 0 || played.inPlay == 0)
        return state;

    state.inPlay = true;
    state.area = played.sceneName;
    state.form = played.form;
    state.adult = played.adult != 0;
    state.maxHearts = played.maxHearts;
    state.day = played.day;
    state.minuteOfDay = played.minuteOfDay;
    state.checksGotten = played.checksGotten;
    state.checksTotal = played.checksTotal;
    Combo_DiscordAddOtherGame(playingMm, played, &state);

    const ComboAnchor::DiscordRoomInfo room = ComboAnchor::Combo_Anchor_DiscordRoomInfo();
    state.coopPlayers = room.playersOnline;
    state.locationsHidden = room.locationsHidden;
    return state;
}

static void Combo_DiscordTick() {
    static auto sLastSnapshot = std::chrono::steady_clock::time_point{};
    const auto now = std::chrono::steady_clock::now();
    if (!g_discordSnapshotDue.exchange(false) && now - sLastSnapshot < kDiscordSnapshotInterval)
        return;
    sLastSnapshot = now;
    const uint32_t settings = ComboUI_GetDiscordSettings ? ComboUI_GetDiscordSettings() : 0;
    const bool enabled = ComboDiscord::SettingOn(settings, ComboDiscord::kSettingEnabled);
    g_discord.Publish(enabled, enabled ? Combo_DiscordState() : ComboDiscord::PresenceState{}, settings);
}

// Per-frame drain seam (SOH_/MM_SetSharedTickCb). Gated on both saves resident.
static void Combo_SharedTick() try {
    Combo_ApTick();
    Combo_DrainBossRelease();
    Combo_DrainReleaseCollect();
    Combo_DiscordTick();
    if (!g_sharedReconcilePending || g_sharedMask == 0)
        return;
    if (g_comboCompletionSlot < 0 || g_MmSaveInMemorySlot != g_comboCompletionSlot)
        return;
    g_sharedReconcilePending = false; // clear BEFORE raising — a pass that moved a tier re-arms it
    Combo_SharedReconcileNow();
} catch (const std::exception& e) {
    ComboLog::Error() << "[ComboShip] Combo_SharedTick threw: " << e.what();
} catch (...) { ComboLog::Error() << "[ComboShip] Combo_SharedTick threw a non-std exception"; }

// Seed utilities — Ship_Hash/Ship_Random are not exported from libultraship, so implement inline.
// FNV-1a 32-bit hash: deterministic string-to-uint32 used to derive the master seed.
static uint32_t ComboHash(const char* str) {
    if (!str)
        return 0;
    uint32_t h = 2166136261u;
    while (*str) {
        h ^= static_cast<unsigned char>(*str++);
        h *= 16777619u;
    }
    return h;
}
// ComboShip (#135): resolve the starting-game CVar (0=OOT, 1=MM, 2=Random 50-50 off the master seed).
// ComboRandoHeadless.cpp duplicates this; the derivation string must stay byte-identical.
static bool ResolveStartingGameMM(int cfg, uint32_t masterSeed) {
    if (cfg == 2)
        return (ComboHash(("startingGame:" + std::to_string(masterSeed)).c_str()) & 1u) != 0;
    return cfg == 1;
}

// Simple xorshift32 used for a random seed when none is provided.
static int ComboRandRange(int minV, int maxV) {
    static uint32_t s =
        0x9E3779B9u ^ static_cast<uint32_t>(std::chrono::steady_clock::now().time_since_epoch().count() & 0xFFFFFFFFu);
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    int range = maxV - minV + 1;
    return minV + (range > 0 ? static_cast<int>(s % static_cast<uint32_t>(range)) : 0);
}

static int g_PendingMMFileNum = -1;
// The pending MM entry is a save loaded from file select, not Link crossing from Hyrule.
static bool g_PendingMMEntryIsSaveLoad = false;

// ComboShip: write a seed's spoiler under its own hash-icon name. Returns the path (empty on failure).
// Worker-safe: pointing the CVar at it is a separate main-thread step (RememberComboSpoiler).
static std::filesystem::path WriteComboSpoiler(const nlohmann::json& fileHash, const std::string& json) {
    std::error_code ec;
    std::filesystem::create_directories(ComboRando::ConsolidatedDir(), ec);
    auto path = ComboRando::ComboSpoilerPath(fileHash);
    std::ofstream out(path, std::ios::trunc);
    if (!out.is_open()) {
        ComboLog::Error() << "[ComboShip] could not write spoiler " << path.string();
        return {};
    }
    out << json;
    return path;
}

// ComboShip: mark a spoiler as the one a restart reloads. MAIN THREAD ONLY — this writes a CVar and
// saves the config, and libultraship's ConsoleVariable map is unlocked (same race as the apply below).
static void RememberComboSpoiler(const std::filesystem::path& path) {
    if (!SOH_SetComboSpoilerPath || path.empty())
        return;
    // Absolute: WriteComboSpoiler returns a CWD-relative path, which stops resolving if the game is
    // ever launched from another directory (shortcut, launcher, debugger).
    std::error_code ec;
    auto abs = std::filesystem::absolute(path, ec);
    SOH_SetComboSpoilerPath((ec ? path : abs).string().c_str());
}

// ComboShip: a silent auto-reload must not let the pending seed's settings overwrite the user's
// gRando.* CVars on disk. MM reads gRando.* only at slot-bind, so its restore is deferred there
// (not inline in Combo_OnReloadRequest like OOT's). See docs/deviations/rando.md.
static std::string g_PendingMMSettingsJson;     // seed's MM settings, applied right before slot-bind
static std::string g_UserMMSettingsSnapshot;    // user's MM settings, restored right after slot-bind
static bool g_ComboReloadRestoreUserMM = false; // false for an explicit drop (seed settings stick)

// Forward decl: defined later, called from RunComboFill on every successful in-game generation.
// playthroughOut (optional) receives the structured sphere playthrough for the consolidated file.
static void WriteComboPlaythrough(const std::string& spoilerJson, const ComboRando::OracleFns& ootOracle,
                                  const ComboRando::OracleFns& mmOracle, const std::string& seedLabel,
                                  nlohmann::json* playthroughOut = nullptr, const std::string& sohDump = "",
                                  const std::string& mmDump = "", ComboRando::CwGoal goal = {}, bool mmStart = false,
                                  uint32_t sharedMask = 0);

static void FailComboFill(ComboRando::ComboGenProgress* progress, const char* msg) {
    if (progress) {
        progress->SetError(msg);
        progress->success.store(false);
        progress->done.store(true);
        progress->running.store(false);
    }
    ComboLog::Warn() << "[ComboShip] RunComboFill: " << msg << "\n";
    RestoreLoadedSlotGoal(); // a bailed generation must not leave the menu goal in the DLLs
    g_GenerateBusy.store(false);
}

// ComboShip: worker that runs the combined-logic fill (or no-logic fallback) on a background
// thread, reports progress via the ComboGenProgress struct, and stashes placements.
static void RunComboFillBody(std::string inputSeed, ComboRando::ComboGenProgress* progress) {
    auto fail = [&](const char* msg) { FailComboFill(progress, msg); };
    // Window closed mid-generate: fail out (no retry, nothing written) once the current DLL call returns.
    auto cancelled = [&] {
        if (!ComboRando::GenCancelled(progress))
            return false;
        if (Combo_MM_Rando_Restore)
            Combo_MM_Rando_Restore();
        fail("generation cancelled (window closed)");
        return true;
    };

    if (!SOH_DumpRandoStaticData || !MM_DumpRandoStaticData) {
        fail("dump functions not resolved");
        return;
    }

    if (inputSeed.empty())
        inputSeed = std::to_string(ComboRandRange(0, 1000000));
    const uint32_t baseSeed = ComboHash(inputSeed.c_str());
    uint32_t masterSeed = baseSeed;

    // ComboShip (#136): the combo-owned goal. Read via soh.dll — the launcher has no CVar access.
    ComboRando::CwGoal goal;
    if (SOH_ReadComboGoalCVars) {
        int required = 0, total = -1;
        goal.hunt = SOH_ReadComboGoalCVars(&required, &total) != 0;
        goal.required = goal.hunt ? required : 0;
        goal.total = total; // kept even for bosses, so each game's own piece slider is forced to 0
    }
    if (goal.hunt && goal.required < 1) {
        fail("Triforce Hunt needs at least 1 required piece");
        return;
    }
    // Games (ComboGames.h): Combo, OoT only or MM only. A solo seed starts in its game and has no Shared Items.
    const ComboRando::ComboGames games =
        ComboRando::ComboGamesFromInt(SOH_ReadComboGamesCVar ? SOH_ReadComboGamesCVar() : 0);
    const bool solo = ComboRando::ComboGamesSolo(games);
    // ComboShip (#135): 0 = OOT, 1 = MM, 2 = Random (resolved per attempt below).
    const int startCfg = ComboRando::ComboGamesStartingGameCfg(
        games, SOH_ReadComboStartingGameCVar ? SOH_ReadComboStartingGameCVar() : 0);
    bool pinStartOot = false; // Random: after an MM-start attempt fails, fall back silently to OOT
    bool resolvedMmStart = false;
    // Shared Items: read via soh.dll — the launcher has no CVar access.
    const uint32_t sharedMask = solo ? 0 : (SOH_ReadComboSharedCVars ? SOH_ReadComboSharedCVars() : 0);
    if (solo)
        ComboLog::Info() << "[ComboShip] RunComboFill: games = " << ComboRando::ComboGamesKey(games)
                         << " (solo: items stay in their own game, no Shared Items)\n";

    std::string sohDump, mmDump, spoiler, lastFillError, sohHintDump;
    bool usedCombinedFill = false;
    nlohmann::json playthroughJson = nlohmann::json::array(); // structured sphere playthrough (combined-fill only)
    ComboRando::RequirednessResult pareDownResult;            // cross-hint Phase 3 WotH/foolish classification
    // ComboShip: checkName -> OOT area, computed once from sohHintDump right after the winning attempt's
    // dump (below) for the pare-down call.
    std::unordered_map<std::string, std::string> ootCheckAreasCache;

    // ComboShip: checkName -> area/region string, from each game's own dump, for the pare-down
    // (foolish-area rollup).
    auto buildOotCheckAreas = [](const std::string& hintDumpJson) {
        std::unordered_map<std::string, std::string> out;
        try {
            auto hd = nlohmann::json::parse(hintDumpJson.empty() ? "{}" : hintDumpJson);
            for (auto& c : hd.value("checks", nlohmann::json::array())) {
                std::string name = c.value("name", ""), area = c.value("area", "");
                if (!name.empty() && !area.empty())
                    out.emplace(std::move(name), std::move(area));
            }
        } catch (...) { ComboLog::Caught("reading the OoT hint areas"); }
        return out;
    };
    auto buildMmCheckAreas = [](const std::string& dumpJson) {
        std::unordered_map<std::string, std::string> out;
        try {
            auto d = nlohmann::json::parse(dumpJson.empty() ? "{}" : dumpJson);
            const auto locHints = d.value("locationHints", nlohmann::json::object());
            for (auto& [chk, region] : locHints.items())
                out.emplace(chk, region.get<std::string>());
        } catch (...) { ComboLog::Caught("reading the MM hint areas"); }
        return out;
    };

    const bool haveOracles = Combo_SOH_Rando_Reset && Combo_SOH_Rando_SetOwnedItems &&
                             Combo_SOH_Rando_GetReachableChecks && Combo_SOH_Rando_PlaceItem && Combo_MM_Rando_Reset &&
                             Combo_MM_Rando_SetOwnedItems && Combo_MM_Rando_GetReachableChecks &&
                             Combo_MM_Rando_PlaceItem && Combo_MM_Rando_Restore;
    // Stale soh.dll: refuse rather than fall back to an ungated fill, which would silently reintroduce
    // portal-unreachable (softlockable) seeds. See docs/deviations/rando.md.
    if (haveOracles && !Combo_SOH_Rando_GetPortalOpen) {
        fail("stale soh.dll: Combo_SOH_Rando_GetPortalOpen missing, portal gate unavailable");
        return;
    }

    // Whole-fill retries (GAP-4): each attempt re-derives the master seed, so dumps, confined placement,
    // and prices re-roll deterministically per attempt. Budget lives in CrossWorldRando.h.
    // full-coop-sync §B1: entrance randomization reshuffles per attempt and gets a bigger budget.
    g_MmEntranceSettings = Combo_ReadMmEntranceSettings();
    g_MmEntrances = {};
    // A solo seed never crosses between the games, so every cross-game setting is inert in it: no cross-game doors,
    // no Unified Inventory, and no credit for the other game's forms in logic.
    g_CrossSettings = solo ? ComboRando::CrossSettings{} : Combo_ReadCrossSettings();
    g_Cross = {};
    g_genUnifiedInventory = !solo && Combo_ReadUnifiedInventorySetting();
    g_genFormLogicCredit = !solo && Combo_ReadFormLogicCreditSetting();
    g_genLostWoodsLink = !solo && Combo_ReadLostWoodsLinkSetting();
    const int kFillAttempts = (g_MmEntranceSettings.Any() || g_CrossSettings.Any()) ? ComboRando::kEntranceFillAttempts
                                                                                    : ComboRando::kFillAttempts;
    for (int attempt = 0; attempt < kFillAttempts && !usedCombinedFill; ++attempt) {
        if (cancelled())
            return;
        // Space each retry's seed far apart (golden-ratio step) so attempts don't correlate.
        masterSeed = baseSeed + attempt * 0x9E3779B9u;
        ResetCrossItemDedupForSeed(masterSeed);
        // Random's LAST attempt always resolves OOT, so Random can never hard-fail on an MM-start attempt.
        const bool mmStart = !pinStartOot && !(startCfg == 2 && attempt + 1 == kFillAttempts) &&
                             ResolveStartingGameMM(startCfg, masterSeed);

        // ComboShip: seed OOT's rando RNG BEFORE the dump so its shop/scrub/merchant setup (which runs
        // both inside the dump and again at SOH_ApplyRandoPlacements) makes identical choices each time.
        if (SOH_SetComboRandoSeed)
            SOH_SetComboRandoSeed(masterSeed);
        if (MM_SetComboRandoSeed)
            MM_SetComboRandoSeed(masterSeed);
        // Must precede the dumps: OOT's FinalizeSettings and MM's GeneratePools shape their pools
        // (wincon, Majora soul removal, piece count) from the goal.
        if (SOH_SetComboGoal)
            SOH_SetComboGoal(goal.hunt ? 1 : 0, goal.required, ComboRando::CwOotPieces(goal.total, games));
        if (MM_SetComboGoal)
            MM_SetComboGoal(goal.hunt ? 1 : 0, goal.required, ComboRando::CwMmPieces(goal.total, games));
        // Same reason (#135): an MM start forces OOT's age/forest/exclusions, which shape its pool.
        if (SOH_SetComboStartingGame)
            SOH_SetComboStartingGame(mmStart ? 1 : 0);
        // Shared Items: shapes OOT's wallet force before the dump (settings.cpp reads gComboSharedMask).
        if (SOH_SetComboSharedItems)
            SOH_SetComboSharedItems(sharedMask);
        if (SOH_SetComboUnifiedInventory) // before the dump: FinalizeSettings + logic read it
            SOH_SetComboUnifiedInventory(g_genUnifiedInventory ? 1 : 0);
        Combo_PushFormLogicCredit(g_genFormLogicCredit);
        Combo_PushLostWoodsLink(g_genLostWoodsLink);
        Combo_PushMirrorStart(g_genUnifiedInventory, MM_DumpRandoSettings ? MM_DumpRandoSettings() : "{}");

        sohDump = SOH_DumpRandoStaticData();
        mmDump = MM_DumpRandoStaticData();
        if (sohDump.empty() || mmDump.empty()) {
            fail("empty static-data dump");
            return;
        }
        resolvedMmStart = mmStart; // these dumps used it, so whatever spoiler they end up in must record it
        if (goal.hunt) {
            const int pieces = ComboRando::CountPoolTriforcePieces(sohDump, mmDump, games);
            if (pieces < goal.required) {
                fail((std::string("Triforce Hunt needs ") + std::to_string(goal.required) + " pieces but only " +
                      std::to_string(pieces) + " are in the combined pool — raise the Combo menu's pool total")
                         .c_str());
                return;
            }
        }
        // ComboShip: OOT forced placements (Link's Pocket) the static dump can't carry. The fill
        // reserves these out of the cross pool and commits them so the check isn't left unplaced.
        // Read BEFORE the entrance shuffle: it reads the live placement ComboFillConfined just made,
        // and the shuffle's ItemReset would wipe it.
        std::string forcedOot;
        if (SOH_GetForcedPlacements)
            forcedOot = SOH_GetForcedPlacements(masterSeed);

        // ComboShip (#90): OOT entrance shuffle. Runs after the dump (settings finalized) and before the
        // fill, so logic validates the shuffled world. No-op when the entrance options are off.
        Combo_UndoCrossEntrances(); // §B2: the previous attempt's crossed doors go back first
        if (SOH_ShuffleEntrancesForCombo && !SOH_ShuffleEntrancesForCombo(masterSeed)) {
            // A different masterSeed yields a different layout, so reroll rather than sending the user
            // to the settings; the post-loop check reports it if every attempt fails. Mirrors the loop
            // tail's MM restore, which this skips.
            lastFillError = "OOT entrance shuffle found no valid layout — relax the entrance settings";
            ComboLog::Info() << "[ComboShip] RunComboFill: attempt " << (attempt + 1) << "/" << kFillAttempts
                             << " failed: " << lastFillError << "\n";
            if (mmStart && startCfg == 2)
                pinStartOot = true;
            if (Combo_MM_Rando_Restore)
                Combo_MM_Rando_Restore();
            continue;
        }
        // full-coop-sync §B1: MM entrance shuffle, pushed into MM's logic before the fill validates it.
        g_MmEntrances = ComboRando::ShuffleMmEntrancesForAttempt(MM_DumpEntranceGraph, MM_SetEntranceOverrides,
                                                                 g_MmEntranceSettings, masterSeed);
        if (g_MmEntrances.ok) // §B2: cross-game doors, paired from both games' shuffled layouts
            g_Cross = Combo_ShuffleCrossForAttempt(g_CrossSettings, g_MmEntrances.overrides, masterSeed);
        if (!g_MmEntrances.ok || !g_Cross.ok) {
            lastFillError = !g_MmEntrances.ok ? g_MmEntrances.error : g_Cross.error;
            ComboLog::Info() << "[ComboShip] RunComboFill: attempt " << (attempt + 1) << "/" << kFillAttempts
                             << " failed: " << lastFillError << "\n";
            if (Combo_MM_Rando_Restore)
                Combo_MM_Rando_Restore();
            continue;
        }
        if (cancelled())
            return;
        if (!haveOracles)
            break; // no oracles -> no-logic fallback below; the dumps are still needed

        ComboRando::OracleFns ootOracle = {
            Combo_SOH_Rando_Reset,     Combo_SOH_Rando_SetOwnedItems, Combo_SOH_Rando_GetReachableChecks,
            Combo_SOH_Rando_PlaceItem, Combo_SOH_Rando_GetPortalOpen, Combo_SOH_Rando_GetCrossOut
        };
        ComboRando::OracleFns mmOracle = { Combo_MM_Rando_Reset,
                                           Combo_MM_Rando_SetOwnedItems,
                                           Combo_MM_Rando_GetReachableChecks,
                                           Combo_MM_Rando_PlaceItem,
                                           nullptr,
                                           Combo_MM_Rando_GetCrossOut };

        // ComboShip: honor OOT's logic/ALR settings per-game (MM stays all-reachable). The fill gates MM
        // on the portal region via ootOracle.GetPortalOpen; NO_LOGIC bypasses it.
        ComboRando::OotAccess ootAccess = ComboRando::OotAccessFromDump(sohDump);
        auto result = ComboRando::CrossWorldCombinedFill(
            sohDump, mmDump, masterSeed, ootOracle, mmOracle, progress, forcedOot, ootAccess, goal,
            mmStart ? ComboRando::GAME_MM : ComboRando::GAME_OOT, sharedMask, games);
        if (cancelled()) // before the success/retry branch, so a cancel never retries
            return;

        if (result.success) {
            spoiler = result.spoilerJson;
            usedCombinedFill = true;
            ComboLog::Info() << "[ComboShip] RunComboFill: combined-logic fill succeeded (seed=" << masterSeed
                             << ", attempt " << (attempt + 1) << ")\n";
            // ComboShip: cross-hint schema dump (Phase 2) — must run on THIS attempt's still-live OOT
            // Context, before anything re-runs FinalizeSettings (which would re-roll RNG-derived state
            // like trial selection) or the reload-path force-off touches the hint options.
            if (SOH_DumpRandoHintData) {
                sohHintDump = SOH_DumpRandoHintData();
            }
            ootCheckAreasCache = buildOotCheckAreas(sohHintDump); // parsed once, reused below and after the loop
            // ComboShip: requiredness pare-down (Phase 3) — needs the STILL-LIVE oracle session, so it
            // runs before WriteComboPlaythrough (which restores MM internally). Doesn't restore itself;
            // the WriteComboPlaythrough call below (or the loop's own restore) does that once. Skipped
            // entirely when no enabled hint surface consumes requiredness (empty result = all non-required).
            const bool noLogic = ootAccess == ComboRando::OotAccess::NO_LOGIC;
            if (goal.hunt && noLogic) {
                // Any piece substitutes for any other and OOT may be unbeatable by design, so nothing
                // is meaningfully "required" — same compromise as MmOnlyMajoraGoal.
                ComboLog::Info() << "[ComboShip] RunComboFill: pare-down skipped (No Logic + Triforce Hunt)\n";
            } else if (noLogic && games == ComboRando::COMBO_GAMES_OOT) {
                ComboLog::Info() << "[ComboShip] RunComboFill: pare-down skipped (No Logic + OoT only)\n";
            } else if (ComboRando::NeedsRequirednessPareDown(sohHintDump, mmDump)) {
                // NO_LOGIC: gate requiredness on MM only (OOT may be unbeatable by design). A solo seed: its
                // game's boss only.
                pareDownResult = ComboRando::PareDownPlaythrough(
                    result.spoilerJson, ootOracle, mmOracle, nullptr, sohDump, mmDump, ootCheckAreasCache,
                    buildMmCheckAreas(mmDump), ComboRando::RequirednessGoalFor(goal, games, noLogic), !noLogic, mmStart,
                    progress);
            } else {
                ComboLog::Info() << "[ComboShip] RunComboFill: pare-down skipped (no enabled hint surface needs "
                                    "requiredness)\n";
            }
            if (cancelled())
                return;
            // ComboShip: write the sphere-by-sphere playthrough log. Replays reachability via the
            // oracles BEFORE SOH_ApplyRandoPlacements restores the live OOT context, so it can't
            // corrupt the generated seed. Restores MM itself.
            WriteComboPlaythrough(result.spoilerJson, ootOracle, mmOracle, inputSeed, &playthroughJson, sohDump, mmDump,
                                  goal, mmStart, sharedMask);
            if (cancelled())
                return;
        } else {
            lastFillError = result.error;
            ComboLog::Info() << "[ComboShip] RunComboFill: attempt " << (attempt + 1) << "/" << kFillAttempts
                             << " failed: " << lastFillError << "\n";
            if (mmStart && startCfg == 2)
                pinStartOot = true;
        }
        Combo_MM_Rando_Restore();
    }

    if (cancelled())
        return;
    if (haveOracles && !usedCombinedFill) {
        std::string msg =
            std::string("combined fill failed after ") + std::to_string(kFillAttempts) + " attempts — " + lastFillError;
        // #135: explicit MM start hard-fails (Random would have fallen back to OOT by now), and the
        // usual cause is an OOT that an itemless strayed player cannot walk back out of.
        if (startCfg == 1 && !solo)
            msg += " | Starting Game is Majora's Mask, which also requires the OOT->MM portal to stay "
                   "re-openable from an empty OOT start — loosen the OOT access settings (Closed Forest, "
                   "Door of Time, Lock Overworld Doors) or set Starting Game back to Ocarina of Time";
        fail(msg.c_str());
        return;
    }

    if (!usedCombinedFill) {
        spoiler = ComboRando::CrossWorldGenerateSpoiler(sohDump, mmDump, masterSeed);
        ComboLog::Info() << "[ComboShip] RunComboFill: using no-logic fallback (seed=" << masterSeed << ")\n";
    }

    try {
        std::error_code ec;
        std::filesystem::create_directories(ComboRando::ConsolidatedDir(), ec);
        // ComboShip: all per-seed data (placements, foreign, settings, structured playthrough) is
        // assembled into one consolidated spoiler below and written to the pending file.

        auto j = nlohmann::json::parse(spoiler);
        auto foreignArr = j.value("foreign", nlohmann::json::array());

        // ComboShip: resolve human display names for foreign items from the dumps' items arrays
        // (each entry: {name, displayName}). The fill only carries itemName (the grant key:
        // English for OOT, RI_* for MM); displayName feeds toasts/shop text in the check's game.
        // Also carries each item's advancement flag (name -> is-progression) so the collecting game
        // knows whether a foreign item should play the held-up pickup animation.
        auto buildNameMap = [](const std::string& dump, std::unordered_map<std::string, bool>& advOut) {
            std::unordered_map<std::string, std::string> m;
            try {
                auto d = nlohmann::json::parse(dump);
                for (auto& it : d.value("items", nlohmann::json::array())) {
                    std::string n = it.value("name", "");
                    std::string dn = it.value("displayName", "");
                    if (n.empty())
                        continue;
                    advOut[n] = it.value("advancement", false);
                    if (!dn.empty())
                        m.emplace(std::move(n), std::move(dn));
                }
            } catch (...) { ComboLog::Caught("reading a game's check names"); }
            return m;
        };
        std::unordered_map<std::string, bool> ootAdv, mmAdv;
        auto ootNames = buildNameMap(sohDump, ootAdv);
        auto mmNames = buildNameMap(mmDump, mmAdv);

        // ComboShip: OOT's curated ice-trap disguise set — carried into the apply payload (below) and
        // the consolidated spoiler so a reload restores it instead of deriving one from placements.
        nlohmann::json ootIceTrapModels = nlohmann::json::array();
        try {
            ootIceTrapModels = nlohmann::json::parse(sohDump).value("iceTrapModels", nlohmann::json::array());
        } catch (...) { ComboLog::Caught("reading the OoT ice trap models"); }
        for (auto& fm : foreignArr) {
            std::string itemGame = fm.value("itemGame", "");
            std::string itemName = fm.value("itemName", "");
            if (itemGame != "mm" && itemGame != "oot")
                continue; // malformed marker: leave unstamped
            const auto& names = (itemGame == "mm") ? mmNames : ootNames;
            auto it = names.find(itemName);
            if (it != names.end()) {
                fm["displayName"] = it->second;
            }
            const auto& adv = (itemGame == "mm") ? mmAdv : ootAdv;
            auto ait = adv.find(itemName);
            if (ait != adv.end()) {
                fm["advancement"] = ait->second;
            }
        }

        // ComboShip: disguise cross-placed traps as a plausible progression item of their own game.
        ComboRando::AssignTrapDisguises(foreignArr, j.value("oot", nlohmann::json::object()),
                                        j.value("mm", nlohmann::json::object()), sohDump, mmDump, masterSeed);

        // The apply payloads (fed to each game's placement injection) hold the SENTINEL for foreign
        // checks — the check's own game places the sentinel and diverts the real item cross-game. The
        // consolidated spoiler placements (below) instead show the real item name for readability (#1).
        // Only OOT's is built here: OOT applies right after generation, whereas MM applies at slot-bind
        // and re-derives its payload from the consolidated seed (ApplyPayloadFromConsolidated).
        nlohmann::json ootApply = j.value("oot", nlohmann::json::object());
        nlohmann::json ootSpoiler = ootApply; // copy real-name placements before sentinel overwrite
        nlohmann::json mmSpoiler = j.value("mm", nlohmann::json::object());
        for (const auto& fm : foreignArr) {
            std::string cg = fm.value("checkGame", "");
            std::string cn = fm.value("checkName", "");
            if (cn.empty())
                continue;
            std::string dn = fm.value("displayName", fm.value("itemName", ""));
            if (cg == "oot") {
                ootApply[cn] = ComboRando::kForeignSentinelNameOOT;
                if (!dn.empty())
                    ootSpoiler[cn] = dn;
            } else if (cg == "mm" && !dn.empty()) {
                mmSpoiler[cn] = dn;
            }
        }
        // Reserved apply-only key (ootSpoiler was copied above, so it stays a pure placement map).
        ootApply["__iceTrapModels"] = ootIceTrapModels;

        // ComboShip: the gSaveContext-mutating apply (SOH_ApplyRandoPlacements) and the seed-hash set
        // MUST run on the main thread — the worker only computes. Stash their inputs for
        // Combo_FinalizeGenerate, which the main-thread file-select poll runs once it sees done.
        // The OOT seed-hash folds in input-seed + both settings dumps so the icons identify seed and
        // settings (same seed+settings -> matching icons across players).
        uint32_t displaySeed = ComboHash((inputSeed + sohDump + mmDump).c_str());

        // ComboShip: file_hash = the 5 icon indexes the file-select shows, derived from displaySeed
        // exactly as OOT's GenerateHash (decimal padded to 10, five 2-digit pairs).
        std::string seedDigits = std::to_string(displaySeed);
        while (seedDigits.size() < 10)
            seedDigits = "0" + seedDigits;
        nlohmann::json fileHashArr = nlohmann::json::array();
        for (int i = 0; i < 5; ++i)
            fileHashArr.push_back(std::stoi(seedDigits.substr(i * 2, 2)));

        // ComboShip: assemble the single consolidated spoiler — the shareable artifact + the runtime
        // foreign source + remember/drop/hint data. Settings are CVar snapshots so a dropped seed
        // reproduces on any machine. Written now to the pending file (remembered); bound to a per-slot
        // file at Start (Combo_OnOOTSaveInit).
        auto parseOrEmpty = [](FnDumpData fn) -> nlohmann::json {
            if (!fn)
                return nlohmann::json::object();
            try {
                return nlohmann::json::parse(fn());
            } catch (...) {
                ComboLog::Caught("reading a game's settings dump");
                return nlohmann::json::object();
            }
        };
        // Shared Items: the EFFECTIVE mask (families actually trimmed this fill) — a family with no OOT
        // copies was left alone (see CrossWorldRando.h).
        const nlohmann::json sharedItemsJson = j.value("sharedItems", nlohmann::json::array());
        const uint32_t effectiveSharedMask = ComboRando::SharedMaskFromKeys(sharedItemsJson);
        // ComboShip: suffix cross-game item-name collisions (e.g. "Mirror Shield") in the human-readable
        // placements so the consolidated file / plandomizer read unambiguously; each game strips its own
        // "(OOT)"/"(MM)" on apply. Foreign checks are skipped (carried by foreign[]). Shared families are
        // never suffixed (decision 3) — untagged set built from the effective mask.
        ComboRando::SuffixCrossGameItems(ootSpoiler, mmSpoiler, foreignArr, sohDump, mmDump,
                                         ComboRando::SharedUntaggedNames(effectiveSharedMask));

        nlohmann::json consolidated;
        consolidated["fileType"] = ComboRando::kSeedFileType;
        consolidated["version"] = 1;
        consolidated["seed"] = inputSeed;
        consolidated["masterSeed"] = masterSeed;
        consolidated["displaySeed"] = displaySeed;
        consolidated["file_hash"] = fileHashArr;
        // Rolled shop/scrub/merchant prices (from the dumps) travel in the spoiler so the validator
        // and the reload path never guess them — unknown price is never treated as buyable.
        auto pricesOf = [](const std::string& dump) -> nlohmann::json {
            try {
                return nlohmann::json::parse(dump).value("prices", nlohmann::json::object());
            } catch (...) {
                ComboLog::Caught("reading the shop prices");
                return nlohmann::json::object();
            }
        };
        consolidated["oot"] = { { "settings", parseOrEmpty(SOH_DumpRandoSettings) },
                                { "enabledTricks", parseOrEmpty(SOH_DumpEnabledTricks) },
                                { "placements", ootSpoiler },
                                { "prices", pricesOf(sohDump) },
                                { "iceTrapModels", ootIceTrapModels } };
        consolidated["mm"] = { { "settings", parseOrEmpty(MM_DumpRandoSettings) },
                               { "placements", mmSpoiler },
                               { "prices", pricesOf(mmDump) } };
        auto foreignEnriched = ComboRando::BuildForeignArray(foreignArr, effectiveSharedMask);
        consolidated["foreign"] = foreignEnriched;
        // Shared Items: seed-bound, like the goal and starting game.
        consolidated["sharedItems"] = sharedItemsJson;
        if (g_genUnifiedInventory) // owner ruling 2026-11-11 (both Links use every item); seed-bound
            consolidated["unifiedInventory"] = true;
        if (g_genFormLogicCredit) // seed-bound: logic credited the Zora / Goron forms
            consolidated["formLogicCredit"] = true;
        // Seed-bound: logic modelled the Lost Woods link as the crossing; the runtime reads it back, not the menu.
        consolidated[ComboRando::LostWoodsLink::kSeedKey] = g_genLostWoodsLink;
        // Seed-bound: the MQ dungeons logic was filled against, so a reload plays the same layout.
        const nlohmann::json mqDungeons = Combo_DumpMasterQuestDungeons();
        if (mqDungeons.is_array())
            consolidated[ComboRando::kMasterQuestKey] = mqDungeons;
        if (j.contains("sharedStartingMm"))
            consolidated["sharedStartingMm"] = j["sharedStartingMm"]; // MM copies OOT starts with (mirror base)
        consolidated["playthrough"] = ComboRando::PlaythroughLines(playthroughJson);
        // ComboShip (#136): the goal is seed-bound — the runtime latch reads it back from the slot's
        // baked combo.rando, never from the live menu CVars.
        consolidated["goal"] = { { "type", goal.hunt ? "triforceHunt" : "bosses" },
                                 { "requiredPieces", goal.required },
                                 { "totalPieces", goal.total } };
        // ComboShip (#135): the resolved starting game — seed-bound like the goal, never re-rolled.
        consolidated["startingGame"] = resolvedMmStart ? "MM" : "OOT";
        // Games (ComboGames.h): seed-bound too. Absent on older seeds = combo.
        consolidated["games"] = ComboRando::ComboGamesKey(games);
        // ComboShip (#90): OOT entrance layout — informational, reload re-derives it from masterSeed.
        {
            nlohmann::json ootEnt = nlohmann::json::array();
            if (SOH_DumpEntranceOverrides) {
                try {
                    ootEnt = nlohmann::json::parse(SOH_DumpEntranceOverrides());
                } catch (...) { ComboLog::Caught("reading the OoT entrance layout"); }
            }
            consolidated["entrances"] = { { "oot", std::move(ootEnt) } };
            // full-coop-sync §B1: MM layout is STORED (applied from the seed on reload, never re-derived).
            if (g_CrossSettings.Any()) { // §B2: stored, applied from the seed
                consolidated["entrances"]["cross"] = g_Cross.runtime;
                consolidated["entranceSettings"]["cross"] = g_CrossSettings.ToJson();
                consolidated["entranceSpoiler"]["cross"] = g_Cross.spoiler;
            }
            if (g_MmEntranceSettings.Any()) {
                consolidated["entrances"]["mm"] = g_MmEntrances.overrides;
                consolidated["entranceSettings"]["mm"] = g_MmEntranceSettings.ToJson();
                consolidated["entranceSpoiler"]["mm"] = g_MmEntrances.spoiler;
            }
        }
        // ComboShip: cross-game hint generation (Phase 3) — real per-seed hint assignments, from the
        // pare-down computed above. usedCombinedFill guards the no-logic fallback path (no oracles/
        // pare-down data there): that path ships with an empty hints payload, same as before Phase 3.
        consolidated["hints"] = usedCombinedFill ? ComboRando::Generate(masterSeed, sohDump, sohHintDump, mmDump,
                                                                        foreignEnriched, spoiler, pareDownResult, games)
                                                 : nlohmann::json{ { "version", 1 } };
        if (cancelled())
            return;
        g_FinalizeOotApply = ootApply.dump();
        g_FinalizeDisplaySeed = displaySeed;
        g_FinalizeMasterSeed = masterSeed;
        g_ConsolidatedJson = consolidated.dump(2);

        // This seed's own spoiler, so earlier seeds survive instead of being overwritten. The CVar that
        // makes it the remembered one is set by Combo_FinalizeGenerate (main thread).
        g_FinalizeSpoilerPath = WriteComboSpoiler(consolidated["file_hash"], g_ConsolidatedJson);
        ComboLog::Info() << "[ComboShip] RunComboFill: placements computed; spoiler written to "
                         << g_FinalizeSpoilerPath.string() << "\n";

        if (progress) {
            progress->seed.store(masterSeed);
            // The reproducible token is the (resolved) input seed string, not masterSeed: paste it
            // back into the Seed field + same settings to reproduce. For a blank input this is the
            // concrete random string chosen above.
            std::strncpy(progress->seedStr, inputSeed.c_str(), sizeof(progress->seedStr) - 1);
            progress->seedStr[sizeof(progress->seedStr) - 1] = '\0';
            progress->foreignCount.store(static_cast<int>(foreignArr.size()));
            // Per-game contributed check counts = size of each settings-scoped dump pool.
            try {
                progress->ootCheckCount.store(
                    static_cast<int>(nlohmann::json::parse(sohDump).value("checks", nlohmann::json::array()).size()));
                progress->mmCheckCount.store(
                    static_cast<int>(nlohmann::json::parse(mmDump).value("checks", nlohmann::json::array()).size()));
            } catch (...) { ComboLog::Caught("counting the checks of each game"); }
            progress->success.store(true);
            progress->done.store(true);
        }
        g_ComboPendingFinalize.store(true);
    } catch (const std::exception& e) {
        fail((std::string("post-fill exception: ") + e.what()).c_str());
        return;
    }
    RestoreLoadedSlotGoal();
    g_GenerateBusy.store(false);
}

// Any throw from the fill runs the failure path: a worker throw would otherwise std::terminate.
static void RunComboFill(std::string inputSeed, ComboRando::ComboGenProgress* progress) {
    try {
        RunComboFillBody(std::move(inputSeed), progress);
    } catch (const std::exception& e) {
        g_ComboPendingFinalize.store(false);
        FailComboFill(progress, (std::string("exception: ") + e.what()).c_str());
    } catch (...) {
        g_ComboPendingFinalize.store(false);
        FailComboFill(progress, "unknown exception");
    }
}

// ComboShip: headless cross-world generation TEST (COMBO_GENTEST=<count>). Runs the combined fill
// over a seed range; a seed "succeeds" only if every advancement check in both games is reachable
// from an empty start (honoring the OOT->MM portal gate) — i.e. provably 100%-completable. Uses the
// same oracles as the real generator under the current CVars. Returns the FAILED seed count.
static int RunComboGenTest(int numSeeds, uint32_t seedBase) {
    if (!(Combo_SOH_Rando_Reset && Combo_SOH_Rando_SetOwnedItems && Combo_SOH_Rando_GetReachableChecks &&
          Combo_SOH_Rando_PlaceItem && Combo_SOH_Rando_GetPortalOpen && Combo_MM_Rando_Reset &&
          Combo_MM_Rando_SetOwnedItems && Combo_MM_Rando_GetReachableChecks && Combo_MM_Rando_PlaceItem &&
          Combo_MM_Rando_Restore)) {
        ComboLog::Warn() << "[GENTEST] oracle exports unavailable — cannot run\n";
        return -1;
    }
    if (!SOH_DumpRandoStaticData || !MM_DumpRandoStaticData) {
        ComboLog::Warn() << "[GENTEST] dump functions not resolved — cannot run\n";
        return -1;
    }
    ComboRando::OracleFns ootOracle = {
        Combo_SOH_Rando_Reset,     Combo_SOH_Rando_SetOwnedItems, Combo_SOH_Rando_GetReachableChecks,
        Combo_SOH_Rando_PlaceItem, Combo_SOH_Rando_GetPortalOpen, Combo_SOH_Rando_GetCrossOut
    };
    ComboRando::OracleFns mmOracle = { Combo_MM_Rando_Reset,
                                       Combo_MM_Rando_SetOwnedItems,
                                       Combo_MM_Rando_GetReachableChecks,
                                       Combo_MM_Rando_PlaceItem,
                                       nullptr,
                                       Combo_MM_Rando_GetCrossOut };

    ComboLog::Info() << "[GENTEST] running " << numSeeds << " cross-world generations (seedBase=" << seedBase
                     << ") — asserting every advancement item is reachable from an empty start in both games\n";
    const int startCfg = SOH_ReadComboStartingGameCVar ? SOH_ReadComboStartingGameCVar() : 0;
    int failures = 0;
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < numSeeds; ++i) {
        const uint32_t baseSeed = seedBase + static_cast<uint32_t>(i);
        ComboRando::CombinedFillResult result{};
        bool pinStartOot = false; // #135: Random falls back to OOT after a failed MM-start attempt
        // Mirror RunComboFill's whole-fill retries: a seed rejected on attempt 0 is a PASS in-game
        // after one reroll, so counting it FAIL here would inflate the failure rate.
        const ComboRando::EntranceSettings entMm = Combo_ReadMmEntranceSettings(); // §B1
        const ComboRando::CrossSettings entCross = Combo_ReadCrossSettings();      // §B2
        const int attempts =
            (entMm.Any() || entCross.Any()) ? ComboRando::kEntranceFillAttempts : ComboRando::kFillAttempts;
        if (SOH_SetComboUnifiedInventory)
            SOH_SetComboUnifiedInventory(Combo_ReadUnifiedInventorySetting() ? 1 : 0);
        Combo_PushFormLogicCredit(Combo_ReadFormLogicCreditSetting());
        Combo_PushLostWoodsLink(Combo_ReadLostWoodsLinkSetting());
        Combo_PushMirrorStart(Combo_ReadUnifiedInventorySetting(),
                              MM_DumpRandoSettings ? MM_DumpRandoSettings() : "{}");
        for (int attempt = 0; attempt < attempts && !result.success; ++attempt) {
            const uint32_t seed = baseSeed + attempt * 0x9E3779B9u;
            const bool mmStart =
                !pinStartOot && !(startCfg == 2 && attempt + 1 == attempts) && ResolveStartingGameMM(startCfg, seed);
            // Seeds before the dump (shop/scrub choices are seed-derived and made inside it); forced
            // placements before the shuffle, whose ItemReset wipes the placement they read.
            if (SOH_SetComboRandoSeed)
                SOH_SetComboRandoSeed(seed);
            if (MM_SetComboRandoSeed)
                MM_SetComboRandoSeed(seed);
            if (SOH_SetComboStartingGame)
                SOH_SetComboStartingGame(mmStart ? 1 : 0);
            std::string sohDump = SOH_DumpRandoStaticData();
            std::string mmDump = MM_DumpRandoStaticData();
            if (sohDump.empty() || mmDump.empty()) {
                ComboLog::Warn() << "[GENTEST] empty dump — cannot run\n";
                return -1;
            }
            std::string forcedOot;
            if (SOH_GetForcedPlacements)
                forcedOot = SOH_GetForcedPlacements(seed);
            // Per-seed OOT entrance layout, exactly like the real generator (no-op when the options are off).
            Combo_UndoCrossEntrances(); // §B2: the previous attempt's crossed doors go back first
            if (SOH_ShuffleEntrancesForCombo && !SOH_ShuffleEntrancesForCombo(seed)) {
                result.error = "OOT entrance shuffle found no valid layout";
                if (mmStart && startCfg == 2)
                    pinStartOot = true;
                Combo_MM_Rando_Restore();
                continue; // a different masterSeed yields a different layout — reroll, like RunComboFill
            }
            {
                auto ent = ComboRando::ShuffleMmEntrancesForAttempt(MM_DumpEntranceGraph, MM_SetEntranceOverrides,
                                                                    entMm, seed);
                auto cross =
                    ent.ok ? Combo_ShuffleCrossForAttempt(entCross, ent.overrides, seed) : ComboRando::CrossAttempt{};
                if (!ent.ok || !cross.ok) {
                    result.error = !ent.ok ? ent.error : cross.error;
                    Combo_MM_Rando_Restore();
                    continue;
                }
            }
            result = ComboRando::CrossWorldCombinedFill(sohDump, mmDump, seed, ootOracle, mmOracle, nullptr, forcedOot,
                                                        ComboRando::OotAccessFromDump(sohDump), {},
                                                        mmStart ? ComboRando::GAME_MM : ComboRando::GAME_OOT);
            if (!result.success && mmStart && startCfg == 2)
                pinStartOot = true;
            Combo_MM_Rando_Restore(); // reset the MM oracle's snapshot guard for the next fill
        }
        if (result.success) {
            ComboLog::Info() << "[GENTEST]   seed " << baseSeed << " PASS\n";
        } else {
            ComboLog::Warn() << "[GENTEST]   seed " << baseSeed << " FAIL: " << result.error << "\n";
            ++failures;
        }
    }
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    if (failures == 0) {
        ComboLog::Info() << "[GENTEST] RESULT: PASS — " << numSeeds << "/" << numSeeds
                         << " seeds fully completable (cross-game), " << ms << " ms\n";
    } else {
        ComboLog::Error() << "[GENTEST] RESULT: FAIL — " << failures << "/" << numSeeds
                          << " seeds could not place all progression reachably, " << ms << " ms\n";
    }
    return failures;
}

// ComboShip: headless cross-world PLAYTHROUGH log (COMBO_PLAYTHROUGH=<seed>). Replays an
// already-generated spoiler sphere by sphere, listing each item in obtainable order across both
// games (OOT->MM portal honored) until BEATABLE (Ganon goal + Majora's Lair both reachable). Full
// log to saves/combo/slot0.playthrough.txt. Restores the MM oracle snapshot at the end (drives MM
// here). Called from the env-gated entry and from RunComboFill. See docs/deviations/rando.md.
static void WriteComboPlaythrough(const std::string& spoilerJson, const ComboRando::OracleFns& ootOracle,
                                  const ComboRando::OracleFns& mmOracle, const std::string& seedLabel,
                                  nlohmann::json* playthroughOut, const std::string& sohDump, const std::string& mmDump,
                                  ComboRando::CwGoal goal, bool mmStart, uint32_t sharedMask) {
    // Thin wrapper over the shared traversal (combo/rando/ComboPlaythrough.h); passes this build's
    // MM oracle-restore pointer. A playthroughOut here means the spoiler's playthrough section, which
    // lists progression only; the text-log path and the headless validator keep every step.
    ComboRando::RunPlaythrough(spoilerJson, ootOracle, mmOracle, seedLabel, Combo_MM_Rando_Restore, playthroughOut,
                               sohDump, mmDump,
                               ComboRando::OotAccessFromDump(sohDump) != ComboRando::OotAccess::NO_LOGIC,
                               /*progressionOnly*/ playthroughOut != nullptr, goal, mmStart, sharedMask);
}

// Env-gated entry: COMBO_PLAYTHROUGH=<seed> generates that seed headless, then writes its log.
static void RunComboPlaythrough(const std::string& inputSeed) {
    if (!(Combo_SOH_Rando_Reset && Combo_SOH_Rando_SetOwnedItems && Combo_SOH_Rando_GetReachableChecks &&
          Combo_SOH_Rando_PlaceItem && Combo_SOH_Rando_GetPortalOpen && Combo_MM_Rando_Reset &&
          Combo_MM_Rando_SetOwnedItems && Combo_MM_Rando_GetReachableChecks && Combo_MM_Rando_PlaceItem &&
          Combo_MM_Rando_Restore)) {
        ComboLog::Warn() << "[PLAYTHROUGH] oracle exports unavailable\n";
        return;
    }
    if (!SOH_DumpRandoStaticData || !MM_DumpRandoStaticData) {
        ComboLog::Warn() << "[PLAYTHROUGH] dump functions not resolved\n";
        return;
    }
    ComboRando::OracleFns ootOracle = {
        Combo_SOH_Rando_Reset,     Combo_SOH_Rando_SetOwnedItems, Combo_SOH_Rando_GetReachableChecks,
        Combo_SOH_Rando_PlaceItem, Combo_SOH_Rando_GetPortalOpen, Combo_SOH_Rando_GetCrossOut
    };
    ComboRando::OracleFns mmOracle = { Combo_MM_Rando_Reset,
                                       Combo_MM_Rando_SetOwnedItems,
                                       Combo_MM_Rando_GetReachableChecks,
                                       Combo_MM_Rando_PlaceItem,
                                       nullptr,
                                       Combo_MM_Rando_GetCrossOut };
    std::string seedStr = inputSeed.empty() ? "1" : inputSeed;
    const uint32_t baseSeed = ComboHash(seedStr.c_str());
    std::string sohDump, mmDump;
    ComboRando::CombinedFillResult fill{};
    const int startCfg = SOH_ReadComboStartingGameCVar ? SOH_ReadComboStartingGameCVar() : 0;
    bool pinStartOot = false, resolvedMmStart = false; // #135, same fallback as RunComboFill
    // Mirror RunComboFill including its retries — the player's seed may have come from attempt 1, and
    // validating only attempt 0 would either report "did not generate" or log a world they never got.
    const ComboRando::EntranceSettings entMm = Combo_ReadMmEntranceSettings(); // §B1
    const ComboRando::CrossSettings entCross = Combo_ReadCrossSettings();      // §B2
    const int attempts =
        (entMm.Any() || entCross.Any()) ? ComboRando::kEntranceFillAttempts : ComboRando::kFillAttempts;
    if (SOH_SetComboUnifiedInventory)
        SOH_SetComboUnifiedInventory(Combo_ReadUnifiedInventorySetting() ? 1 : 0);
    Combo_PushFormLogicCredit(Combo_ReadFormLogicCreditSetting());
    Combo_PushLostWoodsLink(Combo_ReadLostWoodsLinkSetting());
    Combo_PushMirrorStart(Combo_ReadUnifiedInventorySetting(), MM_DumpRandoSettings ? MM_DumpRandoSettings() : "{}");
    for (int attempt = 0; attempt < attempts && !fill.success; ++attempt) {
        const uint32_t masterSeed = baseSeed + attempt * 0x9E3779B9u;
        const bool mmStart =
            !pinStartOot && !(startCfg == 2 && attempt + 1 == attempts) && ResolveStartingGameMM(startCfg, masterSeed);
        if (SOH_SetComboRandoSeed)
            SOH_SetComboRandoSeed(masterSeed);
        if (MM_SetComboRandoSeed)
            MM_SetComboRandoSeed(masterSeed);
        if (SOH_SetComboStartingGame)
            SOH_SetComboStartingGame(mmStart ? 1 : 0);
        sohDump = SOH_DumpRandoStaticData();
        mmDump = MM_DumpRandoStaticData();
        if (sohDump.empty() || mmDump.empty()) {
            ComboLog::Warn() << "[PLAYTHROUGH] empty static-data dump\n";
            return;
        }
        // Read before the entrance shuffle: its ItemReset wipes the placement this reads.
        std::string forcedOot;
        if (SOH_GetForcedPlacements)
            forcedOot = SOH_GetForcedPlacements(masterSeed);
        Combo_UndoCrossEntrances(); // §B2: the previous attempt's crossed doors go back first
        if (SOH_ShuffleEntrancesForCombo && !SOH_ShuffleEntrancesForCombo(masterSeed)) {
            fill.error = "OOT entrance shuffle found no valid layout";
            if (mmStart && startCfg == 2)
                pinStartOot = true;
            Combo_MM_Rando_Restore();
            continue;
        }
        {
            auto ent = ComboRando::ShuffleMmEntrancesForAttempt(MM_DumpEntranceGraph, MM_SetEntranceOverrides, entMm,
                                                                masterSeed);
            auto cross =
                ent.ok ? Combo_ShuffleCrossForAttempt(entCross, ent.overrides, masterSeed) : ComboRando::CrossAttempt{};
            if (!ent.ok || !cross.ok) {
                fill.error = !ent.ok ? ent.error : cross.error;
                Combo_MM_Rando_Restore();
                continue;
            }
        }
        fill = ComboRando::CrossWorldCombinedFill(sohDump, mmDump, masterSeed, ootOracle, mmOracle, nullptr, forcedOot,
                                                  ComboRando::OotAccessFromDump(sohDump), {},
                                                  mmStart ? ComboRando::GAME_MM : ComboRando::GAME_OOT);
        if (!fill.success) {
            if (mmStart && startCfg == 2)
                pinStartOot = true;
            Combo_MM_Rando_Restore();
        } else {
            resolvedMmStart = mmStart;
        }
    }
    if (!fill.success) {
        ComboLog::Warn() << "[PLAYTHROUGH] seed '" << seedStr << "' did not generate: " << fill.error << "\n";
        return;
    }
    // restores MM at the end
    WriteComboPlaythrough(fill.spoilerJson, ootOracle, mmOracle, seedStr, nullptr, sohDump, mmDump, {},
                          resolvedMmStart);
}

// ComboShip: synchronous generate — used only by the headless COMBO_AUTOGEN_SEED path. The UI
// registers Combo_OnGenerateThreaded instead. Reentrancy-guarded via g_GenerateBusy.
static void Combo_OnGenerateRequest(const char* inputSeed, ComboRando::ComboGenProgress* progress) {
    if (g_GenerateBusy.exchange(true)) {
        // Already running — ignore the duplicate request.
        if (progress) {
            progress->SetError("generate already in progress");
            progress->done.store(true);
        }
        return;
    }
    RunComboFill(std::string(inputSeed ? inputSeed : ""), progress);
}

// ComboShip: UI-driven (non-blocking) generate — registered as the generate-request callback and
// invoked on the main thread from SOH_TriggerComboGenerate. Spawns the worker so the main loop keeps
// rendering + playing music + animating progress. The previous worker is always finished by now
// (reentry is gated on soh's combo generating flag + g_GenerateBusy here), but join it to recycle the
// std::thread object. The gSaveContext apply happens later on the main thread (Combo_PollFinalize).
static void Combo_OnGenerateThreaded(const char* inputSeed) {
    // Reject if a worker is running OR a finalize is still pending (apply not yet run on main thread).
    if (g_ComboPendingFinalize.load() || g_GenerateBusy.exchange(true)) {
        ComboLog::Warn() << "[ComboShip] generate already in progress — ignoring duplicate request\n";
        return;
    }
    if (g_GenerateThread.joinable())
        g_GenerateThread.join(); // recycle the finished previous worker's thread object
    g_ComboProgress.Reset();
    g_ComboProgress.done.store(false);
    g_ComboProgress.running.store(true);
    std::string seed(inputSeed ? inputSeed : "");
    // RunComboFill clears g_GenerateBusy when it finishes; the finalize gate then blocks re-trigger
    // until the main-thread apply runs. Call RunComboFill directly (busy is already held).
    g_GenerateThread = std::thread([seed]() { RunComboFill(seed, &g_ComboProgress); });
}

// ComboShip: cross-hint Phase 3 — "hints" only contains "oot" for a seed CrossHints::Generate actually
// ran on; older/no-logic-fallback seeds keep the Phase 2 {"version":1} scaffold and fall back to the
// pre-Phase-3 force-off behavior (back-compat).
// ComboShip: slices the "hints" sub-object out of the consolidated spoiler once (parse-once — this
// used to be two separate re-parses of the whole consolidated blob just to check/extract one field).
static nlohmann::json ComboHintsJsonFrom(const std::string& consolidatedJson) {
    try {
        return nlohmann::json::parse(consolidatedJson).value("hints", nlohmann::json::object());
    } catch (...) {
        ComboLog::Caught("reading the hints of a seed");
        return nlohmann::json::object();
    }
}

// ComboShip: main-thread finalize — the gSaveContext-mutating apply + seed-hash set. Runs from
// Combo_PollFinalize on the main thread once the worker has stashed its result. NEVER call from the
// worker thread (that race crashed the prior threaded attempt).
static void Combo_FinalizeGenerate() {
    nlohmann::json hints = ComboHintsJsonFrom(g_ConsolidatedJson);
    bool hintsPresent = hints.contains("oot");
    if (SOH_SetComboHintsPresent)
        SOH_SetComboHintsPresent(hintsPresent ? 1 : 0);
    if (SOH_ApplyRandoPlacements) {
        SOH_ApplyRandoPlacements(g_FinalizeOotApply.c_str());
        ComboLog::Info() << "[ComboShip] Combo_FinalizeGenerate: OOT placements applied\n";
    } else if (SOH_SetSeedGenerated) {
        SOH_SetSeedGenerated(1);
    }
    if (SOH_SetComboSeedHash)
        SOH_SetComboSeedHash(g_FinalizeDisplaySeed);
    RememberComboSpoiler(g_FinalizeSpoilerPath); // worker wrote the file; the CVar is ours to set
    g_FinalizeSpoilerPath.clear();
    if (hintsPresent && SOH_ApplyComboHints)
        SOH_ApplyComboHints(hints.dump().c_str());
    // #169: a fresh generation always re-rolls (vanilla gen-only semantics), and claims the seed on
    // the way through so later loads of THIS seed leave the user's manual edits alone.
    Combo_FireGenRollHooksOnce(g_FinalizeMasterSeed, /*force=*/true);
    // A fresh generation's live MM CVars already ARE this seed's settings, so slot-bind must fall
    // through to reading them directly — clear any stale reload-restore state left by an unstarted
    // pending seed (else it would apply THAT seed's MM settings over this generation's placements).
    g_PendingMMSettingsJson.clear();
    g_UserMMSettingsSnapshot.clear();
    g_ComboReloadRestoreUserMM = false;
    g_ComboProgress.running.store(false);
}

// ComboShip: poll callback the file-select loop calls each frame on the main thread. Runs the
// pending finalize (apply) when the worker has succeeded. Returns 1 once generation is fully
// resolved (finalized or failed) so soh clears its generating flag; 0 while still working.
static int Combo_PollFinalize() {
    if (g_ComboPendingFinalize.exchange(false)) {
        Combo_FinalizeGenerate();
        return 1;
    }
    // No pending finalize: resolved iff the worker is done and not still running.
    if (!g_ComboProgress.done.load() || g_GenerateBusy.load())
        return 0;
    // A failed gen must not leave an earlier seed's "generated" state (success fanfare + Start).
    if (!g_ComboProgress.success.load() && SOH_SetSeedGenerated)
        SOH_SetSeedGenerated(0);
    return 1;
}

// ComboShip: read a candidate consolidated seed file. True only if it opens, parses and is ours.
static bool TryLoadComboSeedFile(const std::filesystem::path& p, nlohmann::json& out) {
    std::ifstream in(p);
    if (!in.is_open())
        return false;
    try {
        nlohmann::json j;
        in >> j;
        if (!ComboRando::IsSeedFileType(j.value("fileType", std::string()))) {
            ComboLog::Warn() << "[ComboShip] reload: " << p.string() << " is not a Ship2Ship seed file\n";
            return false;
        }
        out = std::move(j);
        return true;
    } catch (const std::exception& e) {
        ComboLog::Warn() << "[ComboShip] reload: could not parse " << p.string() << ": " << e.what() << "\n";
        return false;
    }
}

// ComboShip: a stored-relative path (or one from a different CWD) also gets tried next to the exe.
static std::filesystem::path ResolveComboSeedPath(const std::string& file) {
    std::filesystem::path p(file);
    std::error_code ec;
    if (std::filesystem::exists(p, ec))
        return p;
    // Was Windows-only (GetModuleFileNameW inline); ComboExeDir is the portable spelling, so the
    // re-root now works on every platform. It matters most on macOS, where a Finder-launched .app
    // starts with CWD "/" and a relative seed path resolves nowhere at all.
    if (const auto dir = ComboExeDir(); !dir.empty()) {
        // A relative path re-rooted at the exe; a moved absolute one by name under the seed dir.
        for (const auto& alt : { dir / p.relative_path(), dir / ComboRando::ConsolidatedDir() / p.filename() })
            if (std::filesystem::exists(alt, ec))
                return alt;
    }
    return p;
}

// ComboShip: newest readable combo seed in the Randomizer dir — recovers an auto-load when the
// remembered path is lost (e.g. a wiped CVar) while the seed files are still there.
static std::filesystem::path FindNewestComboSeed(nlohmann::json& out) {
    std::error_code ec;
    std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> found;
    for (const auto& dir :
         { ComboRando::ConsolidatedDir(), ResolveComboSeedPath(ComboRando::ConsolidatedDir().string()) }) {
        for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            if (!it->is_regular_file(ec) || it->path().extension() != ".json")
                continue;
            found.emplace_back(std::filesystem::last_write_time(it->path(), ec), it->path());
        }
        if (!found.empty())
            break;
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& [t, p] : found)
        if (TryLoadComboSeedFile(p, out))
            return p;
    return {};
}

enum class SeedApplyMode { SilentAutoLoad, ExplicitDrop };
static int Combo_ApplySeedJson(const nlohmann::json& loaded, SeedApplyMode mode, const std::string& file);

// ComboShip: reload a consolidated seed file (the remembered pending file when path is null/empty, or
// a dropped file) and make it playable WITHOUT regenerating. Runs synchronously on the MAIN thread
// (called from the file-select), so the gSaveContext-mutating apply is safe. Restores both games'
// settings, runs the pool prep, re-applies the saved OOT placements + seed-hash, stashes the MM
// placements, and keeps the consolidated JSON in memory so "Start Randomizer" writes the per-slot
// file. Returns 1 on success. The hash string is recomputed from displaySeed for the per-slot name.
static int Combo_OnReloadRequest(const char* path) {
    if (g_GenerateBusy.load() || g_ComboPendingFinalize.load()) {
        ComboLog::Warn() << "[ComboShip] reload: skipped — a generation is in flight\n";
        return 0; // a generation is in flight — don't race it
    }
    // A null/empty path is the silent first-frame auto-reload; a non-empty path is an explicit drop
    // (a deliberate seed switch, so its settings are allowed to become the new persisted baseline).
    bool isSilentAutoLoad = !(path && path[0]);
    std::string file;
    nlohmann::json j;
    // The resolve/scan below touches the filesystem and may throw (path conversion, bad_alloc); this
    // runs under a C-ABI callback, so nothing may unwind past it.
    try {
        if (!isSilentAutoLoad) {
            // An explicit drop never falls back to another seed: a failed drop is a real error.
            auto dropped = ResolveComboSeedPath(path);
            if (!TryLoadComboSeedFile(dropped, j)) {
                ComboLog::Warn() << "[ComboShip] reload: dropped file '" << path << "' could not be loaded\n";
                return 0;
            }
            file = dropped.string();
        } else {
            std::string remembered = SOH_GetComboSpoilerPath ? SOH_GetComboSpoilerPath() : "";
            if (remembered.empty()) {
                ComboLog::Warn() << "[ComboShip] reload: no remembered seed path — scanning "
                                 << ComboRando::ConsolidatedDir().string() << "\n";
            } else {
                auto resolved = ResolveComboSeedPath(remembered);
                if (TryLoadComboSeedFile(resolved, j))
                    file = resolved.string();
                else
                    ComboLog::Warn() << "[ComboShip] reload: remembered seed '" << remembered
                                     << "' is missing or unreadable — scanning "
                                     << ComboRando::ConsolidatedDir().string() << "\n";
            }
            if (file.empty()) {
                auto recovered = FindNewestComboSeed(j);
                if (recovered.empty()) {
                    ComboLog::Warn() << "[ComboShip] reload: no combo seed found to auto-load\n";
                    return 0;
                }
                file = recovered.string();
                ComboLog::Info() << "[ComboShip] reload: recovered newest seed " << file << "\n";
                RememberComboSpoiler(recovered); // repair the lost/stale remembered path
            }
        }
    } catch (const std::exception& e) {
        ComboLog::Error() << "[ComboShip] reload: seed lookup failed: " << e.what() << "\n";
        return 0;
    } catch (...) {
        ComboLog::Error() << "[ComboShip] reload: seed lookup failed: non-std exception\n";
        return 0;
    }
    return Combo_ApplySeedJson(j, isSilentAutoLoad ? SeedApplyMode::SilentAutoLoad : SeedApplyMode::ExplicitDrop, file);
}

// ComboShip: the apply half of a seed reload, split out of Combo_OnReloadRequest. MAIN THREAD ONLY.
//   SilentAutoLoad — the remembered seed at boot: user's rando settings restored afterwards.
//   ExplicitDrop   — a dropped file: its settings become the persisted baseline.
static int Combo_ApplySeedJson(const nlohmann::json& loaded, SeedApplyMode mode, const std::string& file) {
    const bool isSilentAutoLoad = mode != SeedApplyMode::ExplicitDrop; // "restore the user's settings"
    if (g_GenerateBusy.load() || g_ComboPendingFinalize.load()) {
        ComboLog::Warn() << "[ComboShip] seed apply: skipped — a generation is in flight\n";
        return 2; // busy, not failed (Combo_OnReloadRequest checks this itself first)
    }
    // An Archipelago seed's texts are rewritten to be safe in the games' message text before anything uses them.
    nlohmann::json apSeed;
    if (ComboRando::IsApSeed(loaded)) {
        const std::string problem = ComboRando::ApSeedProblem(loaded);
        if (!problem.empty()) {
            ComboLog::Error() << "[ComboShip] seed apply: refusing the Archipelago seed " << file << ": " << problem
                              << "\n";
            return 0;
        }
        apSeed = loaded;
        ComboRando::ApSanitizeSeed(apSeed);
    }
    const nlohmann::json& j = apSeed.is_null() ? loaded : apSeed;
    try {
        uint32_t masterSeed = j.value("masterSeed", 0u);
        ResetCrossItemDedupForSeed(masterSeed);
        uint32_t displaySeed = j.value("displaySeed", 0u);
        // ComboShip (#136): push the seed's goal before anything re-derives OOT's settings-scoped pool
        // or MM's — the forced wincon/hunt toggle decides what those pools contain.
        {
            auto g = j.value("goal", nlohmann::json::object());
            const int hunt = g.value("type", std::string("bosses")) == "triforceHunt" ? 1 : 0;
            const int required = hunt ? g.value("requiredPieces", 0) : 0;
            // Absent on seeds made before the combined total — -1 leaves each game's own slider alone.
            const int total = g.value("totalPieces", -1);
            const auto seedGames = ComboRando::ComboGamesFromKey(j.value("games", std::string("ootmm")));
            PushComboGames(seedGames);
            if (SOH_SetComboGoal)
                SOH_SetComboGoal(hunt, required, ComboRando::CwOotPieces(total, seedGames));
            if (MM_SetComboGoal)
                MM_SetComboGoal(hunt, required, ComboRando::CwMmPieces(total, seedGames));
            // Log-only sanity check: a hand-edited/plandomized spoiler could ask for more pieces than it
            // actually places, which is unwinnable. Loud, but the load still proceeds (the file is the
            // player's own artifact and the rest of it may be perfectly fine).
            if (hunt) {
                int placed = 0;
                for (const char* gk : { "oot", "mm" }) {
                    const auto pl = j.value(gk, nlohmann::json::object()).value("placements", nlohmann::json::object());
                    for (const auto& [chk, item] : pl.items()) {
                        if (!item.is_string())
                            continue;
                        const std::string bare = ComboRando::StripGameSuffix(item.get<std::string>());
                        placed += (bare == ComboRando::kOotTriforcePiece || bare == ComboRando::kMmTriforcePiece);
                    }
                }
                if (placed < required)
                    ComboLog::Error() << "[ComboShip] Reload: ERROR — seed needs " << required
                                      << " Triforce Pieces but only " << placed
                                      << " are placed; this seed cannot be completed\n";
            }
            // ComboShip (#135): same ordering rule — an MM start forces OOT settings that shape its pool.
            if (SOH_SetComboStartingGame)
                SOH_SetComboStartingGame(j.value("startingGame", std::string("OOT")) == "MM" ? 1 : 0);
            // Shared Items: re-push so the wallet force (settings.cpp) matches this seed before FinalizeSettings.
            if (SOH_SetComboSharedItems)
                SOH_SetComboSharedItems(
                    ComboRando::SharedMaskFromKeys(j.value("sharedItems", nlohmann::json::array())));
            if (SOH_SetComboUnifiedInventory) // owner ruling 2026-11-11: shapes OOT logic + masks-as-adult force
                SOH_SetComboUnifiedInventory(j.value("unifiedInventory", false) ? 1 : 0);
            Combo_PushFormLogicCredit(j.value("formLogicCredit", false)); // a seed without the key was made without it
            Combo_PushLostWoodsLink(
                !ComboRando::ComboGamesSolo(seedGames) &&
                j.value(ComboRando::LostWoodsLink::kSeedKey, ComboRando::LostWoodsLink::kModelledWhenSeedLacksKey));
            Combo_PushMirrorStart(
                j.value("unifiedInventory", false),
                j.value("mm", nlohmann::json::object()).value("settings", nlohmann::json::object()).dump());
        }
        auto oot = j.value("oot", nlohmann::json::object());
        auto mm = j.value("mm", nlohmann::json::object());
        std::string ootSettings = oot.value("settings", nlohmann::json::object()).dump();
        std::string mmSettings = mm.value("settings", nlohmann::json::object()).dump();

        // Only OOT's payload is rebuilt here — MM re-derives its own at slot-bind time.
        std::string ootPlacements = ComboRando::ApplyPayloadFromConsolidated(j, ComboRando::GAME_OOT).dump();

        // Spoiler prices override the seeded re-roll (settings may have drifted since generation).
        // Absent on pre-price spoilers: log and fall back to the re-roll (OOT) / zero prices (MM).
        auto ootPrices = oot.value("prices", nlohmann::json::object());
        auto mmPrices = mm.value("prices", nlohmann::json::object());
        if (ootPrices.empty() || mmPrices.empty())
            ComboLog::Info() << "[ComboShip] Reload: spoiler predates price export; shop prices may not match logic\n";
        if (SOH_SetCheckPrices)
            SOH_SetCheckPrices(ootPrices.dump().c_str());
        if (MM_SetCheckPrices)
            MM_SetCheckPrices(mmPrices.dump().c_str());

        // Silent auto-load: snapshot the user's current settings so they can be put back once the
        // seed's OOT settings have done their job (reproduction), instead of persisting to disk.
        std::string userOotSnapshot;
        if (isSilentAutoLoad && SOH_DumpRandoSettings) {
            userOotSnapshot = SOH_DumpRandoSettings();
            if (userOotSnapshot.empty())
                ComboLog::Info() << "[ComboShip] Reload: SOH_DumpRandoSettings returned empty snapshot\n";
        }

        // OOT: restore settings -> seed RNG -> prep settings-scoped pool -> re-derive entrances ->
        // apply placements -> hash.
        if (SOH_RestoreRandoSettings)
            SOH_RestoreRandoSettings(ootSettings.c_str());
        if (SOH_SetComboRandoSeed)
            SOH_SetComboRandoSeed(masterSeed);
        Combo_PushMasterQuestDungeons(j); // after the seed push, which unpins; before the prep that rolls the set
        // MM too: MM_InitRandoSaveFile writes finalSeed (junk/trap variety, clock-shuffle roll) from
        // the combo seed — without this a reloaded seed gets finalSeed=0 and diverges from the author.
        if (MM_SetComboRandoSeed)
            MM_SetComboRandoSeed(masterSeed);
        if (SOH_PrepRandoContext)
            SOH_PrepRandoContext();
        // Same deterministic call as generation — reproduces (or clears) this seed's entrance layout.
        Combo_UndoCrossEntrances(); // §B2: a previous generation's crossed doors must not linger in OOT's graph
        if (SOH_ShuffleEntrancesForCombo && !SOH_ShuffleEntrancesForCombo(masterSeed)) {
            ComboLog::Warn() << "[ComboShip] reload: OOT entrance shuffle failed to re-derive — aborting\n";
            // Restore first: bailing here would otherwise leave the seed's OOT CVars as the baseline.
            if (isSilentAutoLoad && SOH_RestoreRandoSettings)
                SOH_RestoreRandoSettings(userOotSnapshot.c_str());
            return 0;
        }
        // full-coop-sync §B1: the MM entrance layout is applied from the seed, never re-derived.
        if (MM_SetEntranceOverrides)
            MM_SetEntranceOverrides(
                j.value("entrances", nlohmann::json::object()).value("mm", nlohmann::json::object()).dump().c_str());
        bool hintsPresent = j.value("hints", nlohmann::json::object()).contains("oot");
        if (SOH_SetComboHintsPresent)
            SOH_SetComboHintsPresent(hintsPresent ? 1 : 0);
        if (SOH_ApplyRandoPlacements)
            SOH_ApplyRandoPlacements(ootPlacements.c_str());
        if (SOH_SetComboSeedHash)
            SOH_SetComboSeedHash(displaySeed);
        if (hintsPresent && SOH_ApplyComboHints)
            SOH_ApplyComboHints(j.value("hints", nlohmann::json::object()).dump().c_str());
        // #169: a seed recipient never runs Combo_FinalizeGenerate, so roll here too — the ctx seed is
        // set by now, so it reproduces the generator's colors exactly. Not sync-gated: each hook
        // subscriber checks its own CVars, and the latch keeps this to once per seed.
        Combo_FireGenRollHooksOnce(masterSeed);

        // Reproduction is done — put the user's OOT settings back so ship2ship.json (and the menu)
        // stay authoritative. An explicit drop instead keeps the seed's settings as the new baseline.
        // Gated on isSilentAutoLoad alone: an empty dump (warned above) must not skip the restore,
        // else the seed's OOT CVars would stick and leak to ship2ship.json — the bug being fixed.
        if (isSilentAutoLoad && SOH_RestoreRandoSettings)
            SOH_RestoreRandoSettings(userOotSnapshot.c_str());

        // MM: MM_InitRandoSaveFile reads gRando.* CVars, but only at slot-bind time (Combo_OnOOTSaveInit),
        // which may be many frames away — stash the seed's settings there instead of writing them now,
        // so they never leak into ship2ship.json before (or without) a slot ever being started.
        if (isSilentAutoLoad && MM_DumpRandoSettings)
            g_UserMMSettingsSnapshot = MM_DumpRandoSettings();
        else
            g_UserMMSettingsSnapshot.clear();
        g_PendingMMSettingsJson = mmSettings;
        g_ComboReloadRestoreUserMM = isSilentAutoLoad;
        // An explicit drop makes the seed the new baseline immediately for OOT (above); mirror that
        // for MM here instead of waiting for slot-bind, so quit-before-Start doesn't persist a mixed
        // OOT=seed/MM=old-user ship2ship.json.
        if (!isSilentAutoLoad && MM_RestoreRandoSettings)
            MM_RestoreRandoSettings(mmSettings.c_str());

        // Keep the loaded seed so Start binds it to the chosen slot; recompute the hash-icon filename.
        g_ConsolidatedJson = j.dump(2);
        g_FinalizeDisplaySeed = displaySeed;
        // Remember it so it survives a restart before Start. Re-filed under its hash name so the
        // remembered path always holds the content just loaded, never a same-named older spoiler.
        RememberComboSpoiler(j.contains("file_hash") ? WriteComboSpoiler(j["file_hash"], g_ConsolidatedJson)
                                                     : std::filesystem::path(file));
        // Populate the shared progress so the comboui Generate panel shows the remembered seed
        // (seed string, per-game check counts, cross-game count) just like a fresh generation.
        g_ComboProgress.Reset();
        std::string seedStr = j.value("seed", std::string());
        std::strncpy(g_ComboProgress.seedStr, seedStr.c_str(), sizeof(g_ComboProgress.seedStr) - 1);
        g_ComboProgress.seedStr[sizeof(g_ComboProgress.seedStr) - 1] = '\0';
        g_ComboProgress.seed.store(masterSeed);
        g_ComboProgress.ootCheckCount.store(static_cast<int>(oot.value("placements", nlohmann::json::object()).size()));
        g_ComboProgress.mmCheckCount.store(static_cast<int>(mm.value("placements", nlohmann::json::object()).size()));
        g_ComboProgress.foreignCount.store(static_cast<int>(j.value("foreign", nlohmann::json::array()).size()));
        g_ComboProgress.success.store(true);
        g_ComboProgress.done.store(true);
        g_ComboProgress.running.store(false);

        ComboLog::Info() << "[ComboShip] reloaded combo seed from " << file << "\n";
        return 1;
    } catch (const std::exception& e) {
        ComboLog::Error() << "[ComboShip] reload failed: " << e.what() << "\n";
        return 0;
    } catch (...) {
        ComboLog::Error() << "[ComboShip] reload failed: non-std exception\n";
        return 0;
    }
}

// Empty the foreign map, cross-hints and crossed doors a previously loaded combo slot pushed into both DLLs.
static void Combo_ClearComboRando() {
    if (SOH_LoadComboRando)
        SOH_LoadComboRando(nullptr);
    if (MM_LoadComboRando)
        MM_LoadComboRando(nullptr);
}

// What a seed, or the shared state of a combo save, leaves in a slot's container. A vanilla slot has none of it.
static void Combo_EraseSeedAndSharedState(int fileNum) {
    std::lock_guard<std::mutex> lk(g_containerMutex);
    auto& c = LoadOrCreateContainer(fileNum);
    for (const char* key : { "rando", "completion", "health", "bottleShelf", "link", ComboRando::kApKey })
        c["combo"].erase(key);
    FlushContainer(fileNum);
}

// A new vanilla slot, whichever game: no seed is bound. Anything a combo save that sat in this slot left in the
// container is dropped (the MM save too, which a vanilla Majora's Mask slot then makes anew), so the slot starts as a
// plain file of its game.
static void Combo_InitVanillaSlot(int fileNum, const ComboRando::ComboMode& mode) {
    {
        std::lock_guard<std::mutex> lk(g_containerMutex);
        LoadOrCreateContainer(fileNum)["mm"] = nullptr;
    }
    Combo_EraseSeedAndSharedState(fileNum);
    if (g_MmSaveInMemorySlot == fileNum)
        g_MmSaveInMemorySlot = -1; // the MM save that sat in this slot is gone
    Combo_SetSlotMode(fileNum, mode);
    LoadComboCompletion(fileNum); // the loaded slot is now this vanilla one: game = its own, nothing seed-bound
    Combo_ClearComboRando();
    Combo_PushHintTrackerData(fileNum);
}

static ComboRando::OotQuest Combo_OotQuestOfSohQuest(int sohQuest) {
    return sohQuest == ComboRando::kSohQuestMaster ? ComboRando::OOT_QUEST_MQ : ComboRando::OOT_QUEST_NORMAL;
}

// A new vanilla OoT slot: no MM save is made.
static void Combo_InitVanillaOotSlot(int fileNum, ComboRando::OotQuest quest) {
    Combo_InitVanillaSlot(fileNum, ComboRando::ComboMode::VanillaOot(quest));
    ComboLog::Info() << "[ComboShip] Created VANILLA OoT slot " << fileNum
                     << (quest == ComboRando::OOT_QUEST_MQ ? " (Master Quest)" : " (Normal quest)");
}

// A new vanilla Majora's Mask slot: MM makes its own new-file save, with the name entered on OoT's file select. The OoT
// half holds only that name and the slot's place, and is never played: the slot's last game is MM, so loading it goes
// straight into MM (Combo_ResumeMMIfLastSavedThere).
static void Combo_InitVanillaMmSlot(int fileNum) {
    Combo_InitVanillaSlot(fileNum, ComboRando::ComboMode::VanillaMm());
    if (!MM_InitVanillaSaveFile) {
        ComboLog::Error() << "[ComboShip] ERROR: MM has no vanilla save creation, slot " << fileNum
                          << " has no MM save.";
        return;
    }
    unsigned char playerName[8] = { 0x3E, 0x3E, 0x3E, 0x3E, 0x3E, 0x3E, 0x3E, 0x3E }; // 0x3E = N64 blank glyph
    if (SOH_GetCurrentPlayerName)
        SOH_GetCurrentPlayerName(playerName);
    MM_InitVanillaSaveFile(fileNum, playerName);
    // MM's write brought the live shared state (health, bottle shelf) of whatever slot was last played along.
    Combo_EraseSeedAndSharedState(fileNum);
    Combo_SetLastGame(fileNum, ComboRando::GAME_MM);
    ComboLog::Info() << "[ComboShip] Created VANILLA Majora's Mask slot " << fileNum;
}

// A new back-to-back slot: vanilla Ocarina of Time, then vanilla Majora's Mask, one save of each and no seed. MM's
// save is made now, as for a vanilla Majora's Mask slot, but the slot's last game is OoT: it is played first and MM is
// entered through the Lost Woods once Ganon is beaten. The OoT half's quest is the one OoT just stored for the file
// (the Master Quest setting, or Normal Quest without oot-mq.o2r), so the mode records what the save plays, and the
// Back to back page's other choices are stored the same way: read once here, fixed for the file after.
static void Combo_InitBackToBackSlot(int fileNum) {
    const ComboRando::OotQuest quest =
        Combo_OotQuestOfSohQuest(SOH_GetNewSaveStoredQuest ? SOH_GetNewSaveStoredQuest() : ComboRando::kSohQuestNormal);
    const ComboRando::BackToBack::OptionBits options =
        SOH_GetNewSaveBackToBackOptions ? SOH_GetNewSaveBackToBackOptions() : ComboRando::BackToBack::DefaultOptions();
    Combo_InitVanillaSlot(fileNum, ComboRando::ComboMode::BackToBack(quest, options));
    if (!MM_InitVanillaSaveFile) {
        ComboLog::Error() << "[ComboShip] ERROR: MM has no vanilla save creation, slot " << fileNum
                          << " has no MM save.";
        return;
    }
    unsigned char playerName[8] = { 0x3E, 0x3E, 0x3E, 0x3E, 0x3E, 0x3E, 0x3E, 0x3E }; // 0x3E = N64 blank glyph
    if (SOH_GetCurrentPlayerName)
        SOH_GetCurrentPlayerName(playerName);
    MM_InitVanillaSaveFile(fileNum, playerName);
    Combo_EraseSeedAndSharedState(fileNum); // MM's write brought the live shared state of the last slot played along
    Combo_SetLastGame(fileNum, ComboRando::GAME_OOT);
    ComboLog::Info() << "[ComboShip] Created BACK-TO-BACK slot " << fileNum << " (vanilla OoT"
                     << (quest == ComboRando::OOT_QUEST_MQ ? " Master Quest" : "") << ", then vanilla MM)";
}

// The Archipelago badge of a slot whose container holds a combo.archipelago record, nullptr for any other slot.
static const char* Combo_SlotApBadge(int fileNum) {
    if (!ComboIsValidSlot(fileNum))
        return nullptr;
    std::lock_guard<std::mutex> lk(g_containerMutex);
    auto& c = LoadOrCreateContainer(fileNum);
    auto combo = c.find("combo");
    return combo == c.end() ? nullptr : ComboRando::ApBadgeLabelOf(*combo);
}

// The label the OoT file select draws on a slot: the Archipelago badge, else its mode's (ComboRando::ComboModeLabel).
// Static strings, or nullptr for none.
static const char* Combo_SlotModeLabel(int fileNum) {
    if (const char* apBadge = Combo_SlotApBadge(fileNum))
        return apBadge;
    return ComboRando::ComboModeLabel(Combo_GetSlotMode(fileNum));
}

static void Combo_OnOOTSaveInit(int fileNum) {
    // A new file starts in OOT. Explicit because not every delete path clears the container
    // (DeleteFileOnDeath calls DeleteZeldaFile directly), so a stale MM could otherwise survive here.
    Combo_SetLastGame(fileNum, ComboRando::GAME_OOT);
    // ComboShip (#165/#164): a fresh file starts with an empty personal note (written, never erased —
    // an absent key is the "never migrated" sentinel) and must not inherit the hint read state.
    {
        std::lock_guard<std::mutex> lk(g_containerMutex);
        auto& c = LoadOrCreateContainer(fileNum);
        c["combo"]["notes"] = "";
        if (c["combo"].contains("hintsRead"))
            c["combo"].erase("hintsRead");
        // A mode a deleted save left behind must not reach LoadComboCompletion before this save writes its own.
        c["combo"].erase(ComboRando::kComboModeKey);
        // Each game still holds the Bottle Shelf of the save it last read, and OOT's new save was just written with
        // it. A new save starts with an empty shelf in both games.
        c["combo"].erase("bottleShelf");
        // The same holds for the shared health bar (combo.health). The save last read can be another file's: the
        // file select reads every slot at boot, and erasing a slot leaves the games' state as it was, so a new file
        // made in its place started with that file's hearts (#30: 20 heart containers, 3 filled).
        c["combo"].erase("health");
        g_comboHealthSlots.NewFile(fileNum); // the states emptied just below are this file's
        FlushContainer(fileNum);
    }
    for (FnShelfSet setState :
         { SOH_BottleShelfSetState, MM_BottleShelfSetState, SOH_ComboHealthSetState, MM_ComboHealthSetState }) {
        if (setState)
            setState("{}");
    }
    const int quest = SOH_GetNewSaveQuest ? SOH_GetNewSaveQuest() : ComboRando::kSohQuestRandomizer;
    if (quest == ComboRando::kSohQuestComboMm) {
        Combo_InitVanillaMmSlot(fileNum);
        return;
    }
    if (quest == ComboRando::kSohQuestComboBackToBack) {
        Combo_InitBackToBackSlot(fileNum);
        return;
    }
    if (quest != ComboRando::kSohQuestRandomizer) {
        Combo_InitVanillaOotSlot(fileNum, Combo_OotQuestOfSohQuest(quest));
        return;
    }
    // ComboShip: bind the pending consolidated seed to this slot — bake it into the container's
    // combo.rando (self-contained), then push it into both DLLs so foreign data is live immediately.
    nlohmann::json seed;
    if (!g_ConsolidatedJson.empty()) {
        try {
            seed = nlohmann::json::parse(g_ConsolidatedJson);
        } catch (...) { ComboLog::Caught("reading the pending seed for slot " + std::to_string(fileNum)); }
        {
            std::lock_guard<std::mutex> lk(g_containerMutex);
            auto& c = LoadOrCreateContainer(fileNum);
            if (!seed.is_null())
                c["combo"]["rando"] = seed;
            // An Archipelago seed also marks the save as one; any other seed leaves nothing of an earlier file's.
            c["combo"].erase(ComboRando::kApKey);
            if (ComboRando::IsApSeed(seed))
                c["combo"][ComboRando::kApKey] = ComboRando::ApSaveRecord(seed);
            // A rebaked slot is a NEW seed: a completed prior one must not instantly finish this hunt
            // (or report both bosses already dead). Hint read state is already cleared above.
            if (c.contains("combo") && c["combo"].is_object())
                c["combo"].erase("completion");
            FlushContainer(fileNum);
        }
        LoadComboCompletion(fileNum); // refresh the in-memory latch + push this seed's goal into both DLLs
        if (SOH_LoadComboRando)
            SOH_LoadComboRando(g_ConsolidatedJson.c_str());
        if (MM_LoadComboRando)
            MM_LoadComboRando(g_ConsolidatedJson.c_str());
        ComboLog::Info() << "[ComboShip] baked consolidated seed into container for slot " << fileNum;
        // ComboShip (#135): an MM-start seed routes the fresh file into MM; the launcher handoff then
        // spawns it in South Clock Town (the same place the portal arrives at).
        if (seed.value("startingGame", std::string("OOT")) == "MM") {
            Combo_SetLastGame(fileNum, ComboRando::GAME_MM);
            ComboLog::Info() << "[ComboShip] slot " << fileNum << " starts in Majora's Mask";
        }
    }
    ComboRando::ComboGames seedGames = ComboRando::COMBO_GAMES_BOTH;
    if (seed.is_object())
        seedGames = ComboRando::ComboGamesFromKey(seed.value("games", std::string("ootmm")));
    Combo_SetSlotMode(fileNum, ComboRando::ComboMode::Rando(seedGames));
    // The new-save callback runs on OOT's thread with the entered file name current — carry it into
    // the matching MM save so both files show the player's name.
    unsigned char playerName[8] = { 0x3E, 0x3E, 0x3E, 0x3E, 0x3E, 0x3E, 0x3E, 0x3E }; // 0x3E = N64 blank glyph
    if (SOH_GetCurrentPlayerName)
        SOH_GetCurrentPlayerName(playerName);
    // Re-derived every creation, never cached — a consumed cache left later files with a vanilla MM
    // save, silently disabling every IS_RANDO behavior. See docs/deviations/rando.md.
    std::string mmPlacements;
    if (!seed.is_null())
        mmPlacements = ComboRando::ApplyPayloadFromConsolidated(seed, ComboRando::GAME_MM).dump();
    if (MM_InitRandoSaveFile && !seed.is_null()) {
        ComboLog::Info() << "[ComboShip] Creating RANDO MM save for OOT slot " << fileNum;
        // Re-assert prices from the seed being applied — a failed re-generation after a reload leaves
        // the MM DLL's captured price map holding the failed seed's rolls, not this spoiler's.
        if (MM_SetCheckPrices)
            MM_SetCheckPrices(
                seed.value("mm", nlohmann::json::object()).value("prices", nlohmann::json::object()).dump().c_str());
        // A reloaded seed's MM settings only get written here (MM_InitRandoSaveFile is where MM reads
        // them) — never at reload time, so they can't leak into ship2ship.json before a slot is bound.
        if (!g_PendingMMSettingsJson.empty() && MM_RestoreRandoSettings)
            MM_RestoreRandoSettings(g_PendingMMSettingsJson.c_str());
        if (MM_InitRandoSaveFile(fileNum, mmPlacements.c_str(), playerName) != 0) {
            ComboLog::Error() << "[ComboShip] ERROR: MM rando save creation FAILED for slot " << fileNum
                              << " — this slot's MM save has no placements. Re-create it.";
        } else if (ComboUI_SyncRandomizedCosmetics) {
            // #169: MM has just rolled its own cosmetics (generation hook inside the call above); with
            // sync on, hand it OOT's colors instead so the shared elements match. Roll OOT first: the
            // latch skipped it at load time if the options were off, so enabling them mid-seed still
            // syncs this seed's fresh colors rather than whatever was persisted.
            if (ComboUI_CosmeticsSyncGateEnabled && ComboUI_CosmeticsSyncGateEnabled())
                Combo_FireGenRollHooksOnce(seed.value("masterSeed", 0u));
            ComboUI_SyncRandomizedCosmetics();
        }
        // Silent auto-load: the save now has the seed's settings baked in — return the CVars to the
        // user's config. An explicit drop leaves the seed's settings as the new persisted baseline.
        if (g_ComboReloadRestoreUserMM && MM_RestoreRandoSettings && !g_UserMMSettingsSnapshot.empty())
            MM_RestoreRandoSettings(g_UserMMSettingsSnapshot.c_str());
        g_PendingMMSettingsJson.clear();
        g_UserMMSettingsSnapshot.clear();
        g_ComboReloadRestoreUserMM = false;
    } else {
        // No seed bound to this slot. ComboShip has no vanilla mode, so there is no valid save to
        // create here — fail loudly instead of writing one that looks fine and misbehaves later.
        ComboLog::Error() << "[ComboShip] ERROR: no consolidated seed for slot " << fileNum
                          << " — cannot create an MM rando save. Generate or load a seed first.";
    }
    // ComboShip (#164): the slot's hints are baked and its read state freshly erased — hand both to
    // comboui's Hint Tracker.
    Combo_PushHintTrackerData(fileNum);
    // The creation path builds the save in MM's live gSaveContext.
    g_MmSaveInMemorySlot = fileNum;
    // Shared Items: OOT's starting copies aren't mirrored into the MM oracle's base state at gen time
    // (documented under-approximation) — reconcile now so they reach MM's fresh save for real.
    Combo_SharedReconcileNow();
}

static void Combo_ResumeMMIfLastSavedThere(int fileNum);

// ComboShip: OOT loaded a save (file select / warp). Bring the matching MM save into MM's dormant
// memory so the combo tracker peek shows real MM items before MM is visited. Skipped when that
// slot's MM save is already live in memory — reloading from disk would clobber newer progress.
static void Combo_OnOOTSaveLoad(int fileNum) {
    LoadComboCompletion(fileNum); // refresh both-bosses-beaten flags for this slot
    if (g_activeMode.IsVanilla()) {
        // No seed and, for OoT, no MM save: drop what the slot loaded before this one left in both DLLs, and leave MM's
        // dormant memory unclaimed (the MM tracker may have replaced it with nothing). A vanilla Majora's Mask slot
        // goes into MM, which loads its save itself, as does a back-to-back slot last saved in MM.
        Combo_ClearComboRando();
        Combo_PushHintTrackerData(fileNum);
        g_MmSaveInMemorySlot = -1;
        if (g_activeMode.HasVanillaMmSave())
            Combo_ResumeMMIfLastSavedThere(fileNum);
        return;
    }
    // Push the slot's baked combo rando (foreign map + cross-hints) into both DLLs, once per load.
    {
        std::string rando;
        {
            std::lock_guard<std::mutex> lk(g_containerMutex);
            auto& c = LoadOrCreateContainer(fileNum);
            auto r = c.value("combo", nlohmann::json::object()).value("rando", nlohmann::json());
            if (!r.is_null())
                rando = r.dump();
        }
        if (!rando.empty()) {
            if (SOH_LoadComboRando)
                SOH_LoadComboRando(rando.c_str());
            if (MM_LoadComboRando)
                MM_LoadComboRando(rando.c_str());
        }
    }
    Combo_PushHintTrackerData(fileNum); // #164: this slot's hints + persisted read state
    if (!MM_LoadSaveForCombo || g_MmSaveInMemorySlot == fileNum) {
        Combo_OnTriforceProgress(0, fileNum);
        Combo_SharedReconcileNow(); // Shared Items: full reconcile at slot bind (see the invariant note)
        Combo_ResumeMMIfLastSavedThere(fileNum);
        return;
    }
    ComboLog::Info() << "[ComboShip] Loading MM save for OOT slot " << fileNum << " (tracker peek)";
    // Read-only peek: on failure nothing was loaded, so the slot must NOT be marked resident — stale
    // dormant memory would otherwise pose as this slot's save (and a dormant write would persist it).
    if (MM_LoadSaveForCombo(fileNum) == 0) {
        g_MmSaveInMemorySlot = fileNum;
        // A dormant slot load is exactly the moment MM can finally consume a team-state resync —
        // ask now instead of waiting for foreground entry (MMAnchor::OnSaveLoad is isActive-gated).
        if (MM_Anchor_RequestResync)
            MM_Anchor_RequestResync();
    }
    // Both counters are now live: catch a goal crossed while the game wasn't running (e.g. a teammate's
    // pieces applied to a dormant save). Latched, so it can't roll credits twice.
    Combo_OnTriforceProgress(0, fileNum);
    Combo_SharedReconcileNow(); // Shared Items: same reason — close any gap left by a dormant-only period
    Combo_ResumeMMIfLastSavedThere(fileNum);
}

// ComboShip (#89): resume MM instead of starting OOT when the slot was last played in MM. The
// file-select gate is load-bearing — OnLoadGame also fires on the MM->OOT return and from in-game
// reloads, where this would bounce the player back into MM forever.
static void Combo_ResumeMMIfLastSavedThere(int fileNum) {
    if (!SOH_ParkForComboMMResume || !MM_RunGame || !SOH_IsOnFileSelect || !SOH_IsOnFileSelect()) {
        return;
    }
    if (fileNum < 0 || fileNum > 2) {
        return; // debug select (0xFF) / Boss Rush (0xFE) share FileChoose_LoadGame
    }
    if (Combo_GetLastGame(fileNum) != ComboRando::GAME_MM) {
        return;
    }
    ComboLog::Info() << "[ComboShip] Slot " << fileNum << " was last saved in MM — resuming MM";
    if (MM_SetComboEntryIsResume)
        MM_SetComboEntryIsResume(1); // a real save load: honors MM's Remember Save Location
    g_PendingMMFileNum = fileNum;
    g_PendingMMEntryIsSaveLoad = true;
    SOH_ParkForComboMMResume(); // drops out of OOT's game loop; the launcher then enters MM
}

static void Combo_OnOOTSceneSwitch(int fileNum) {
    ComboLog::Info() << "[ComboShip] Mask Shop entered — switching to MM, slot " << fileNum;
    if (MM_SetComboEntryIsResume)
        MM_SetComboEntryIsResume(0); // portal entry: always arrives in South Clock Town
    g_PendingMMFileNum = fileNum;
    g_PendingMMEntryIsSaveLoad = false;
    // OOT game loop is already exiting (gGameState->running = false set by the hook).
}

// What Link takes from Hyrule into Termina, and back. A vanilla Majora's Mask slot has no Hyrule: nothing is carried
// into it (the pending form, mask, layout and adult Link are cleared, not just left unset, since MM keeps what an
// earlier session pushed and never used), and nothing it holds is carried out.
static void Combo_HandOffToMM(int fileNum) {
    if (g_activeMode.IsVanillaMm()) {
        if (MM_SetComboLinkState)
            MM_SetComboLinkState(0, 0);
        if (MM_SetComboForm)
            MM_SetComboForm(kComboNoPendingForm);
        if (MM_SetComboMask)
            MM_SetComboMask(kComboNoPendingMask);
        if (MM_SetComboButtons)
            MM_SetComboButtons("");
        return;
    }
    // The form, the worn mask and the button layout travel only with Link. A save loaded from file select keeps what
    // MM saved (playerForm, equippedMask, its buttons): OOT's, applied as MM starts, would replace them. Age and tunic
    // come from OOT on every entry.
    const bool crossing = !g_PendingMMEntryIsSaveLoad;
    Combo_PushLinkStateToMM(fileNum, crossing);
    Combo_HandoffSharedHealth(ComboRando::GAME_OOT, ComboRando::GAME_MM, fileNum);
    if (MM_SetComboMask)
        MM_SetComboMask((SOH_GetComboMask && crossing) ? SOH_GetComboMask() : kComboNoPendingMask);
    if (MM_SetComboButtons)
        MM_SetComboButtons((SOH_GetComboButtons && crossing) ? SOH_GetComboButtons() : "");
}

// Why MM handed control back: 0 = portal, 1 = Ctrl+R reset, 2 = owl-save quit (see BenPort.cpp).
static int g_mmReturnKind = 0;

static void Combo_HandOffToOot() {
    if (g_activeMode.IsVanillaMm())
        return;
    // A reset or owl-save quit ends on OOT's file select, so nothing crosses: what MM had would land on the next slot
    // loaded. That slot takes the form OOT's save holds (human if none), starts unmasked, with its own buttons.
    const bool crossing = (g_mmReturnKind == 0);
    if (SOH_SetComboButtons)
        SOH_SetComboButtons((MM_GetComboButtons && crossing) ? MM_GetComboButtons() : "");
    if (SOH_SetComboForm)
        SOH_SetComboForm((MM_GetComboForm && crossing) ? MM_GetComboForm() : kComboNoPendingForm);
    Combo_HandoffSharedHealth(ComboRando::GAME_MM, ComboRando::GAME_OOT, g_comboCompletionSlot);
    if (SOH_SetComboMask)
        SOH_SetComboMask((MM_GetComboMask && crossing) ? MM_GetComboMask() : kComboNoMask);
}

static void Combo_OnMMReturn(int kind) {
    g_mmReturnKind = kind;
    ComboLog::Info() << "[ComboShip] MM returning to OOT (kind=" << kind << ")";
    g_pendingOOTReturn = true;
}

// ---------- Data-file location ----------

// The launcher runs BEFORE libultraship's Context exists, so it cannot call
// Context::LocateFileAcrossAppDirs — but it MUST agree with it, or it checks for archives somewhere
// other than where the game later reads (and the extractor later writes) them. Mirror that order:
//   1. app dir — ComboRando::DataDir, libultraship's rule (SHIP_HOME on macOS/Linux, else CWD).
//   2. exe dir — the portable/loose layout (inside a bundle this is Contents/MacOS).
//   3. CWD     — the original behavior, kept so running from a build dir still works.
// Without step 1 a bundled .app always reported the ROM archives missing: LaunchServices starts it
// with CWD "/", so every bare relative check below was false no matter what the player had extracted.
static bool ComboDataExists(const char* name) {
    std::error_code ec;
    if (std::filesystem::exists(ComboRando::DataDir() / name, ec))
        return true;
    if (const auto dir = ComboExeDir(); !dir.empty() && std::filesystem::exists(dir / name, ec))
        return true;
    return std::filesystem::exists(name, ec);
}

// ---------- O2R existence checks ----------

static bool OOTVanillaArchiveExists() {
    // The OoT *ROM* archive (player-extracted) is oot.o2r. soh.o2r is the bundled PORT
    // archive (assets/fonts) that always ships with the build — it must NOT count here, or a genuine
    // first run (port archive present, ROM not yet extracted) would skip extraction and then hard-exit
    // inside Initialize() when oot.o2r is missing.
    return ComboDataExists("oot.o2r");
}

// Optional: the Master Quest archive (oot-mq.o2r) is extracted from a second, Master Quest OoT ROM.
static bool OOTMasterQuestArchiveExists() {
    return ComboDataExists("oot-mq.o2r");
}

// ROM-derived archive (must be extracted from the player's MM ROM)
static bool MMRomArchiveExists() {
    return ComboDataExists("mm.o2r") || ComboDataExists("mm.zip") || ComboDataExists("mm.otr");
}

// Any MM archive at all (used for general "is MM set up" check)
static bool MMArchivesExist() {
    return MMRomArchiveExists() || ComboDataExists("2ship.o2r");
}

// ComboShip (issue 24): the combined config. Absent => fresh install => offer settings import.
static bool ComboConfigExists() {
    return ComboDataExists(ComboConfigTree::kConfigFileName);
}

// The first-launch import's one check per slot: the screen shows its result (ComboSettingsImportScreen.cpp) and
// the import below takes a file only when it passes, so the screen and the import can't disagree.
static ComboConfigCheck ReadImportFile(const char* path, ComboConfigTree::ConfigKind kind, nlohmann::json& out) {
    if (path == nullptr || *path == '\0') {
        return COMBO_CONFIG_UNREADABLE;
    }
    return ComboConfigTree::ReadConfigFile(path, ComboRando::DataDir() / ComboConfigTree::kConfigFileName, kind, out);
}

// A slot the player left empty, or whose file fails the check, is skipped.
static bool LoadImportFile(const char* path, ComboConfigTree::ConfigKind kind, nlohmann::json& out) {
    return ReadImportFile(path, kind, out) == COMBO_CONFIG_OK;
}

// Per-leaf merge: objects recurse; on a leaf collision (scalar/array) the overlay wins. Keys unique
// to either side are kept. Used with 2Ship as base + SoH as overlay so SoH wins.
static void DeepMerge(nlohmann::json& base, const nlohmann::json& overlay) {
    if (!base.is_object() || !overlay.is_object()) {
        base = overlay;
        return;
    }
    for (auto it = overlay.begin(); it != overlay.end(); ++it) {
        auto found = base.find(it.key());
        if (found != base.end() && found->is_object() && it->is_object()) {
            DeepMerge(*found, *it);
        } else {
            base[it.key()] = it.value();
        }
    }
}

// The SoH and 2Ship slots: a Ship config is a JSON object with a CVars block.
static ComboConfigCheck LauncherCheckShipConfig(const char* path) {
    nlohmann::json unused;
    return ReadImportFile(path, ComboConfigTree::ConfigKind::Ship, unused);
}

// The Ship2Ship/ComboShip slot: another install's ship2ship.json or comboship.json, a Ship config that also has the
// gCombo section.
static ComboConfigCheck LauncherCheckComboShipConfig(const char* path) {
    nlohmann::json unused;
    return ReadImportFile(path, ComboConfigTree::ConfigKind::ComboShip, unused);
}

// The first-launch import takes only the CVars of a Ship2Ship or ComboShip config, limited to what a preset may carry
// plus, on request, the mod lists and controls (ComboPresetScope.h). The Window block and file paths stay behind.
static bool LoadComboShipImport(const ComboSettingsImportResult& res, nlohmann::json& out) {
    nlohmann::json comboJson;
    if (!LoadImportFile(res.comboPath, ComboConfigTree::ConfigKind::ComboShip, comboJson)) {
        return false;
    }
    const bool includeModsAndControls = res.comboIncludeModsAndControls != 0;
    auto keep = [&](const std::string& key) { return ComboPresetScope::IsImportKey(key, includeModsAndControls); };
    out = nlohmann::json::object();
    out[ComboConfigTree::kCVarsBlock] = ComboConfigTree::FilterTree(comboJson[ComboConfigTree::kCVarsBlock], keep);
    // One config shared by both games, versioned by OoT's updaters, so its CVars are already migrated that far.
    const auto version = comboJson.find(ComboConfigTree::kConfigVersionKey);
    if (version != comboJson.end() && version->is_number_unsigned()) {
        out[ComboConfigTree::kConfigVersionKey] = *version;
    }
    return true;
}

// ---------- Entry point ----------

// Co-op hardening (2026-11-13): rolling backup of every save container at launch, BEFORE either game
// can write. A co-op resync deliberately overwrites receiver-local values (HP, rupees, ...) and a bad
// peer state or a bug could do worse; this keeps the last kSaveBackupsKept launches restorable by hand:
// close the game, copy Save/backups/<time>/fileN.combosav back over Save/fileN.combosav.
// The save writer's recovery files (fileN.combosav.temp) are copied too: a slot can live only in one of those.
// Runs first in main, before any container is read, so before any recovery or migration touches the files.
// Best-effort: any failure is logged and the launch continues.
constexpr size_t kSaveBackupsKept = 10;
constexpr const char* kSaveBackupStampFormat = "%Y-%m-%d_%H-%M-%S";
constexpr const char* kSaveBackupStampShape = "dddd-dd-dd_dd-dd-dd"; // 'd' = one digit, any other character literal
constexpr const char* kSaveContainerExtension = ".combosav";

static bool IsSaveContainerFile(const std::filesystem::path& file) {
    if (file.extension() == kSaveContainerExtension)
        return true;
    return file.extension() == ComboContainerIo::kTempExtension && file.stem().extension() == kSaveContainerExtension;
}

// A folder this backup made (named by kSaveBackupStampFormat). Anything else in Save/backups is not ours to prune.
static bool IsSaveBackupFolderName(const std::string& name) {
    const std::string shape = kSaveBackupStampShape;
    if (name.size() != shape.size())
        return false;
    for (size_t i = 0; i < shape.size(); i++) {
        const bool matches =
            shape[i] == 'd' ? std::isdigit(static_cast<unsigned char>(name[i])) != 0 : name[i] == shape[i];
        if (!matches)
            return false;
    }
    return true;
}

// Timestamped names sort chronologically: keep the newest kSaveBackupsKept.
static void PruneSaveBackups(const std::filesystem::path& root) {
    std::error_code ec;
    std::vector<std::filesystem::path> sets;
    for (const auto& e : std::filesystem::directory_iterator(root, ec)) {
        if (e.is_directory(ec) && IsSaveBackupFolderName(e.path().filename().string()))
            sets.push_back(e.path());
    }
    std::sort(sets.begin(), sets.end());
    for (size_t i = 0; i + kSaveBackupsKept < sets.size(); i++)
        std::filesystem::remove_all(sets[i], ec);
}

static void BackupSaveContainersOnLaunch() {
    try {
        std::error_code ec;
        const auto saveDir = ComboRando::SaveDir();
        if (!std::filesystem::is_directory(saveDir, ec))
            return;
        std::vector<std::filesystem::path> files;
        for (const auto& e : std::filesystem::directory_iterator(saveDir, ec)) {
            if (e.is_regular_file(ec) && IsSaveContainerFile(e.path()))
                files.push_back(e.path());
        }
        if (files.empty())
            return;

        const std::time_t now = std::time(nullptr);
        std::tm local{};
#ifdef _WIN32
        localtime_s(&local, &now);
#else
        localtime_r(&now, &local);
#endif
        char stamp[32];
        std::strftime(stamp, sizeof(stamp), kSaveBackupStampFormat, &local);
        const auto root = saveDir / "backups";
        const auto dest = root / stamp;
        std::filesystem::create_directories(dest, ec);
        if (ec) {
            ComboLog::Warn() << "[ComboShip] save backup skipped: cannot create " << dest << " (" << ec.message()
                             << ")\n";
            return;
        }
        size_t copied = 0;
        for (const auto& f : files) {
            std::filesystem::copy_file(f, dest / f.filename(), std::filesystem::copy_options::overwrite_existing, ec);
            if (ec)
                ComboLog::Warn() << "[ComboShip] save backup: cannot copy " << f << " (" << ec.message() << ")\n";
            else
                copied++;
        }
        ComboLog::Info() << "[ComboShip] backed up " << copied << " save file(s) to " << dest.string();
        PruneSaveBackups(root);
    } catch (const std::exception& e) {
        ComboLog::Warn() << "[ComboShip] save backup failed: " << e.what();
    } catch (...) { ComboLog::Info() << "[ComboShip] save backup failed\n"; }
}

// ---------- Fatal boot errors ----------

static constexpr const char* kFatalDialogTitle = "Ship2Ship";

static void ComboShowMessageBox(const std::string& message) {
#ifdef _WIN32
    const int wideLength = MultiByteToWideChar(CP_UTF8, 0, message.c_str(), -1, nullptr, 0);
    std::wstring wide(wideLength > 1 ? wideLength - 1 : 0, L'\0');
    if (wideLength > 1) {
        MultiByteToWideChar(CP_UTF8, 0, message.c_str(), -1, wide.data(), wideLength);
    }
    MessageBoxW(nullptr, wide.c_str(), L"Ship2Ship", MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
#else
    if (SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, kFatalDialogTitle, message.c_str(), nullptr) != 0) {
        std::cerr << "Ship2Ship: could not show the error dialog: " << SDL_GetError() << std::endl;
    }
#endif
}

// The Windows release build has no console, so a boot error that only prints is invisible. Logs it, closes the log
// (the caller frees the game libraries next, or exits), and tells the player.
static void ComboReportFatalBootError(const std::string& message) {
    ComboLog::Error() << "[ComboShip] FATAL: " << message;
    ComboCloseLauncherLog();
    ComboShowMessageBox(message);
}

// `Ship2Ship --ap-tls-probe <host:port> [--verify-host <name>]`: one TLS handshake with the Archipelago client's own
// certificate checks, its result on stdout and as the exit code (ComboArchipelago::RunTlsProbe), without starting the
// games. The CI runs it on the packaged build, so the shipped OpenSSL and CA roots are what is tested.
static bool Combo_RunTlsProbeFlag(int argc, char** argv, int& exitCode) {
    constexpr const char* kProbeFlag = "--ap-tls-probe";
    constexpr const char* kVerifyHostFlag = "--verify-host";
    if (argc < 3 || std::string(argv[1]) != kProbeFlag) {
        return false;
    }
    const std::string verifyHost = argc >= 5 && std::string(argv[3]) == kVerifyHostFlag ? argv[4] : "";
    exitCode = ComboArchipelago::RunTlsProbe(argv[2], verifyHost, Combo_ApBundledRootsPath(), std::cout);
    return true;
}

int main(int argc, char** argv) {
    if (int probeExitCode = 0; Combo_RunTlsProbeFlag(argc, argv, probeExitCode)) {
        return probeExitCode;
    }
    ComboLog::Info() << "Ship2Ship Launcher - Starting...";

#ifdef _WIN32
    // Match SoH's DPI awareness (its SHIPOFHARKINIAN.manifest declares permonitorv2). ComboShip.exe
    // ships no such manifest, so without this Windows renders the framebuffer at the logical
    // (down-scaled) resolution and upscales it — making the whole menu/UI larger and blurrier on
    // >100% display scaling. Must run before any window is created.
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
#else
    RestoreHostLibraryPath();
#endif

    std::set_terminate(ComboTerminateHandler);
    BackupSaveContainersOnLaunch(); // co-op hardening: before any game can write a save

    // --- 1. Load DLLs ---

#ifdef _WIN32
    const char* sohDll = "soh.dll";
    const char* twoShipDll = "2ship.dll";
    const char* comboUiDll = "comboui.dll";
#elif defined(__APPLE__)
    const char* sohDll = "libsoh.dylib";
    const char* twoShipDll = "lib2ship.dylib";
    const char* comboUiDll = "comboui.dylib"; // comboui sets PREFIX "" (see combo/CMakeLists.txt)
#else
    const char* sohDll = "libsoh.so";
    const char* twoShipDll = "lib2ship.so";
    const char* comboUiDll = "comboui.so"; // comboui sets PREFIX "" (see combo/CMakeLists.txt)
#endif

    DllHandle sohModule = LoadDll(ComboModulePath(sohDll).c_str());
    if (!sohModule) {
        ComboReportFatalBootError(std::string("Ship2Ship could not load ") + sohDll + " (" + DllError() +
                                  "). Check that the game files are all in the Ship2Ship folder.");
        return 1;
    }

    DllHandle mmModule = LoadDll(ComboModulePath(twoShipDll).c_str());
    if (!mmModule) {
        ComboReportFatalBootError(std::string("Ship2Ship could not load ") + twoShipDll + " (" + DllError() +
                                  "). Check that the game files are all in the Ship2Ship folder.");
        FreeDll(sohModule);
        return 1;
    }

    // Resolve soh.dll exports
    SOH_Init = (FnVoid)GetSym(sohModule, "SOH_Init");
    SOH_RunMain = (FnRunMain)GetSym(sohModule, "SOH_RunMain");
    SOH_Extract = (FnExtract)GetSym(sohModule, "SOH_Extract");
    SOH_LauncherLog = (FnLauncherLog)GetSym(sohModule, "SOH_LauncherLog");
    if (SOH_LauncherLog) {
        ComboLog::Instance().Attach([](ComboLog::Level level, const std::string& line) {
            return SOH_LauncherLog(static_cast<int>(level), line.c_str()) != 0;
        });
    } else {
        ComboLog::Warn() << "[ComboShip] soh.dll has no SOH_LauncherLog: launcher messages stay on the console";
    }

    if (!SOH_Init || !SOH_RunMain) {
        ComboReportFatalBootError(std::string(sohDll) +
                                  " is missing required Ship2Ship exports (SOH_Init / SOH_RunMain). It is not from "
                                  "the same build as Ship2Ship: reinstall the whole folder.");
        FreeDll(mmModule);
        FreeDll(sohModule);
        return 1;
    }

    // Resolve 2ship.dll exports
    MM_InitArchives = (FnVoid)GetSym(mmModule, "MM_InitArchives");
    MM_Extract = (FnExtract)GetSym(mmModule, "MM_Extract");
    MM_ArchiveCount = (FnInt)GetSym(mmModule, "MM_ArchiveCount");
    SOH_SetOnNewSaveCallback = (FnSetSaveCallback)GetSym(sohModule, "SOH_SetOnNewSaveCallback");
    SOH_SetOnLoadSaveCallback = (FnSetSaveCallback)GetSym(sohModule, "SOH_SetOnLoadSaveCallback");
    SOH_SetOnExitSaveCallback = (FnSetSaveCallback)GetSym(sohModule, "SOH_SetOnExitSaveCallback");
    SOH_GetCurrentPlayerName = (FnGetPlayerName)GetSym(sohModule, "SOH_GetCurrentPlayerName");
    SOH_GetNewSaveQuest = (FnInt)GetSym(sohModule, "SOH_GetNewSaveQuest");
    SOH_GetNewSaveStoredQuest = (FnInt)GetSym(sohModule, "SOH_GetNewSaveStoredQuest");
    SOH_GetNewSaveBackToBackOptions = (FnOptions)GetSym(sohModule, "SOH_GetNewSaveBackToBackOptions");
    MM_LoadSaveForCombo = (FnMMLoadSave)GetSym(mmModule, "MM_LoadSaveForCombo");
    MM_InvalidateOwlBlobSlot = (FnMMInvalidateOwlBlob)GetSym(mmModule, "MM_InvalidateOwlBlobSlot");
    SOH_ParkForComboMMResume = (FnVoid)GetSym(sohModule, "SOH_ParkForComboMMResume");
    MM_SetComboEntryIsResume = (FnMMInitSave)GetSym(mmModule, "MM_SetComboEntryIsResume");
    SOH_IsOnFileSelect = (FnIsOnFileSelect)GetSym(sohModule, "SOH_IsOnFileSelect");
    SOH_SetOnSceneSwitchCallback = (FnSetSceneSwitchCallback)GetSym(sohModule, "SOH_SetOnSceneSwitchCallback");
    MM_RunGame = (FnMMRunGame)GetSym(mmModule, "MM_RunGame");
    SOH_Deinit = (FnSOHDeinit)GetSym(sohModule, "SOH_Deinit");
    SOH_DeinitWindowOnly = (FnSOHDeinit)GetSym(sohModule, "SOH_DeinitWindowOnly");
    SOH_PrepareForTransition = (FnSOHPrepare)GetSym(sohModule, "SOH_PrepareForTransition");
    MM_NotifyComboTransition = (FnMMNotify)GetSym(mmModule, "MM_NotifyComboTransition");
    MM_SetOnComboReturnCallback = (FnMMSetReturnCb)GetSym(mmModule, "MM_SetOnComboReturnCallback");
    SOH_ResumeGame = (FnVoidArgless)GetSym(sohModule, "SOH_ResumeGame");
    SOH_NotifyComboReturn = (FnVoidArgless)GetSym(sohModule, "SOH_NotifyComboReturn");
    MM_ResumeGame = (FnMMResume)GetSym(mmModule, "MM_ResumeGame");
    MM_PrepareForTransition = (FnVoidArgless)GetSym(mmModule, "MM_PrepareForTransition");
    SOH_GetPendingCrossTarget = (FnGetCrossTarget)GetSym(sohModule, "SOH_GetPendingCrossTarget");
    SOH_GetComboLinkState = (int (*)(void))GetSym(sohModule, "SOH_GetComboLinkState");
    MM_SetComboLinkState = (void (*)(int, int))GetSym(mmModule, "MM_SetComboLinkState");
    SOH_GetComboButtons = (const char* (*)(void))GetSym(sohModule, "SOH_GetComboButtons");
    SOH_SetComboButtons = (void (*)(const char*))GetSym(sohModule, "SOH_SetComboButtons");
    MM_GetComboButtons = (const char* (*)(void))GetSym(mmModule, "MM_GetComboButtons");
    MM_SetComboButtons = (void (*)(const char*))GetSym(mmModule, "MM_SetComboButtons");
    MM_SetComboForm = (void (*)(int))GetSym(mmModule, "MM_SetComboForm");
    MM_GetComboForm = (int (*)(void))GetSym(mmModule, "MM_GetComboForm");
    SOH_SetComboForm = (void (*)(int))GetSym(sohModule, "SOH_SetComboForm");
    SOH_GetComboMask = (int (*)(void))GetSym(sohModule, "SOH_GetComboMask");
    SOH_SetComboMask = (void (*)(int))GetSym(sohModule, "SOH_SetComboMask");
    MM_GetComboMask = (int (*)(void))GetSym(mmModule, "MM_GetComboMask");
    MM_SetComboMask = (void (*)(int))GetSym(mmModule, "MM_SetComboMask");
    MM_GetPendingCrossTarget = (FnGetCrossTarget)GetSym(mmModule, "MM_GetPendingCrossTarget");
    SOH_SetTargetEntrance = (FnSetTargetEntrance)GetSym(sohModule, "SOH_SetTargetEntrance");
    MM_SetTargetEntrance = (FnSetTargetEntrance)GetSym(mmModule, "MM_SetTargetEntrance");
    SOH_DumpRandoStaticData = (FnDumpData)GetSym(sohModule, "SOH_DumpRandoStaticData");
    MM_DumpRandoStaticData = (FnDumpData)GetSym(mmModule, "MM_DumpRandoStaticData");
    SOH_DumpRandoSettings = (FnDumpData)GetSym(sohModule, "SOH_DumpRandoSettings");
    SOH_DumpEnabledTricks = (FnDumpData)GetSym(sohModule, "SOH_DumpEnabledTricks");
    MM_DumpRandoSettings = (FnDumpData)GetSym(mmModule, "MM_DumpRandoSettings");
    SOH_DumpRandoHintData = (FnDumpData)GetSym(sohModule, "SOH_DumpRandoHintData");
    SOH_ApplyComboHints = (FnApplyHints)GetSym(sohModule, "SOH_ApplyComboHints");
    SOH_SetComboHintsPresent = (FnSetHintsPresent)GetSym(sohModule, "SOH_SetComboHintsPresent");
    SOH_FireGenerationCompleteHooks = (FnVoidArgless)GetSym(sohModule, "SOH_FireGenerationCompleteHooks");
    // #164: combo Hint Tracker reveal reporting.
    SOH_SetComboHintRevealCb = (FnSetHintRevealOot)GetSym(sohModule, "SOH_SetComboHintRevealCb");
    MM_SetComboHintRevealCb = (FnSetHintRevealMm)GetSym(mmModule, "MM_SetComboHintRevealCb");
    SOH_PrepRandoContext = (FnVoidV)GetSym(sohModule, "SOH_PrepRandoContext");
    SOH_RestoreRandoSettings = (FnTakeStr)GetSym(sohModule, "SOH_RestoreRandoSettings");
    MM_RestoreRandoSettings = (FnTakeStr)GetSym(mmModule, "MM_RestoreRandoSettings");
    SOH_SetCheckPrices = (FnTakeStr)GetSym(sohModule, "SOH_SetCheckPrices");
    MM_SetCheckPrices = (FnTakeStr)GetSym(mmModule, "MM_SetCheckPrices");
    SOH_SetOnComboReloadCallback = (FnSetReloadCb)GetSym(sohModule, "SOH_SetOnComboReloadCallback");
    SOH_SetComboSpoilerPath = (FnTakeStr)GetSym(sohModule, "SOH_SetComboSpoilerPath");
    SOH_GetComboSpoilerPath = (FnDumpData)GetSym(sohModule, "SOH_GetComboSpoilerPath");
    MM_InitRandoSaveFile = (FnMMInitRandoSave)GetSym(mmModule, "MM_InitRandoSaveFile");
    MM_InitVanillaSaveFile = (FnMMInitVanillaSave)GetSym(mmModule, "MM_InitVanillaSaveFile");
    MM_SetComboVanillaSlot = (void (*)(int))GetSym(mmModule, "MM_SetComboVanillaSlot");
    SOH_SetSlotModeLabelCallback = (FnSetSlotModeLabelCb)GetSym(sohModule, "SOH_SetSlotModeLabelCallback");
    SOH_SetOnComboGenerateCallback = (FnSetGenerateCb)GetSym(sohModule, "SOH_SetOnComboGenerateCallback");
    SOH_ApplyRandoPlacements = (FnApplyPlacements)GetSym(sohModule, "SOH_ApplyRandoPlacements");
    SOH_GetForcedPlacements = (FnGetForced)GetSym(sohModule, "SOH_GetForcedPlacements");
    SOH_SetComboRandoSeed = (FnSetComboRandoSeed)GetSym(sohModule, "SOH_SetComboRandoSeed");
    MM_SetComboRandoSeed = (FnSetComboRandoSeed)GetSym(mmModule, "MM_SetComboRandoSeed");
    SOH_SetComboSeedHash = (FnSetComboSeedHash)GetSym(sohModule, "SOH_SetComboSeedHash");
    SOH_SetOnComboGenerateRequestCallback = (FnSetGenReqCb)GetSym(sohModule, "SOH_SetOnComboGenerateRequestCallback");
    SOH_SetSeedGenerated = (FnSetSeedGenerated)GetSym(sohModule, "SOH_SetSeedGenerated");
    SOH_SetComboProgressPtr = (FnSetComboProgressPtr)GetSym(sohModule, "SOH_SetComboProgressPtr");
    SOH_SetOnComboFinalizeCallback = (FnSetComboFinalizeCb)GetSym(sohModule, "SOH_SetOnComboFinalizeCallback");
    MM_BootForCombo = (FnVoidArgless)GetSym(mmModule, "MM_BootForCombo");
    MM_Deinit = (FnVoidArgless)GetSym(mmModule, "MM_Deinit");
    SOH_ResumeForeground = (FnVoidArgless)GetSym(sohModule, "SOH_ResumeForeground");

    // ComboShip-owned unified extraction primitives + split init
    SOH_InitWindowOnly = (FnVoid)GetSym(sohModule, "SOH_InitWindowOnly");
    SOH_FinishInit = (FnVoid)GetSym(sohModule, "SOH_FinishInit");
    SOH_ValidateRom = (ComboFnValidateRom)GetSym(sohModule, "SOH_ValidateRom");
    SOH_ClassifyRom = (ComboFnValidateRom)GetSym(sohModule, "SOH_ClassifyRom");
    SOH_GetRomQuest = (ComboFnRomQuest)GetSym(sohModule, "SOH_GetRomQuest");
    SOH_StartExtraction = (ComboFnStartExtraction)GetSym(sohModule, "SOH_StartExtraction");
    SOH_GetExtractionProgress = (ComboFnGetProgress)GetSym(sohModule, "SOH_GetExtractionProgress");
    MM_ValidateRom = (ComboFnValidateRom)GetSym(mmModule, "MM_ValidateRom");
    MM_ClassifyRom = (ComboFnValidateRom)GetSym(mmModule, "MM_ClassifyRom");
    MM_StartExtraction = (ComboFnStartExtraction)GetSym(mmModule, "MM_StartExtraction");
    MM_GetExtractionProgress = (ComboFnGetProgress)GetSym(mmModule, "MM_GetExtractionProgress");
    SOH_RemoveOutdatedRomArchives = (FnInt)GetSym(sohModule, "SOH_RemoveOutdatedRomArchives");
    MM_RemoveOutdatedRomArchive = (FnInt)GetSym(mmModule, "MM_RemoveOutdatedRomArchive");
    SOH_ApplyImportedConfig = (ComboFnApplyImportedConfig)GetSym(sohModule, "SOH_ApplyImportedConfig");

    // Anchor transport seam exports (Phase 1)
    SOH_SetAnchorSend = (FnSetAnchorSend)GetSym(sohModule, "SOH_SetAnchorSend");
    SOH_SetAnchorConnect = (FnSetAnchorConnect)GetSym(sohModule, "SOH_SetAnchorConnect");
    SOH_SetAnchorDisconnect = (FnSetAnchorDisconnect)GetSym(sohModule, "SOH_SetAnchorDisconnect");
    SOH_Anchor_RecvJson = (FnAnchorRecv)GetSym(sohModule, "SOH_Anchor_RecvJson");
    SOH_Anchor_OnConnected = (FnVoidArgless)GetSym(sohModule, "SOH_Anchor_OnConnected");
    SOH_Anchor_OnDisconnected = (FnVoidArgless)GetSym(sohModule, "SOH_Anchor_OnDisconnected");
    MM_SetAnchorSend = (FnSetAnchorSend)GetSym(mmModule, "MM_SetAnchorSend");
    MM_Anchor_RecvJson = (FnAnchorRecv)GetSym(mmModule, "MM_Anchor_RecvJson");
    MM_Anchor_Activate = (FnVoidArgless)GetSym(mmModule, "MM_Anchor_Activate");
    MM_Anchor_Deactivate = (FnVoidArgless)GetSym(mmModule, "MM_Anchor_Deactivate");
    SOH_Anchor_RequestResync = (FnVoidArgless)GetSym(sohModule, "SOH_Anchor_RequestResync");
    MM_Anchor_RequestResync = (FnVoidArgless)GetSym(mmModule, "MM_Anchor_RequestResync");
    SOH_SetPumpDormant = (FnSetPumpDormant)GetSym(sohModule, "SOH_SetPumpDormant");
    MM_SetPumpDormant = (FnSetPumpDormant)GetSym(mmModule, "MM_SetPumpDormant");
    SOH_Anchor_PumpDormant = (FnVoidArgless)GetSym(sohModule, "SOH_Anchor_PumpDormant");
    MM_Anchor_PumpDormant = (FnVoidArgless)GetSym(mmModule, "MM_Anchor_PumpDormant");
    SOH_Anchor_DiscardDormant = (FnVoidArgless)GetSym(sohModule, "SOH_Anchor_DiscardDormant");
    MM_Anchor_DiscardDormant = (FnVoidArgless)GetSym(mmModule, "MM_Anchor_DiscardDormant");
    SOH_GetObtainedChecks = (FnGetObtainedChecks)GetSym(sohModule, "Combo_SOH_GetObtainedChecks");
    MM_GetObtainedChecks = (FnGetObtainedChecks)GetSym(mmModule, "Combo_MM_GetObtainedChecks");
    SOH_Anchor_SetEnabled = (FnSetAnchorEnabled)GetSym(sohModule, "SOH_Anchor_SetEnabled");
    SOH_ComboToast = (FnComboToast)GetSym(sohModule, "SOH_ComboToast");
    MM_ComboToast = (FnComboToast)GetSym(mmModule, "MM_ComboToast");

    // Cross-game item delivery seam (issue #3)
    SOH_SetCrossDeliver = (FnSetCrossDeliver)GetSym(sohModule, "SOH_SetCrossDeliver");
    MM_SetCrossDeliver = (FnSetCrossDeliver)GetSym(mmModule, "MM_SetCrossDeliver");
    SOH_GrantCrossItem = (FnGrantCrossItem)GetSym(sohModule, "SOH_GrantCrossItem");
    MM_GrantCrossItem = (FnGrantCrossItem)GetSym(mmModule, "MM_GrantCrossItem");
    SOH_SetMarkForeignObtained = (FnSetCrossRoute)GetSym(sohModule, "SOH_SetMarkForeignObtained");
    MM_SetMarkForeignObtained = (FnSetCrossRoute)GetSym(mmModule, "MM_SetMarkForeignObtained");
    SOH_MarkForeignObtained = (FnGrantCrossItem)GetSym(sohModule, "SOH_MarkForeignObtained");
    MM_MarkForeignObtained = (FnGrantCrossItem)GetSym(mmModule, "MM_MarkForeignObtained");
    SOH_SetFinalBossDefeatedCb = (FnSetBossDefeatedCb)GetSym(sohModule, "SOH_SetFinalBossDefeatedCb");
    MM_SetFinalBossDefeatedCb = (FnSetBossDefeatedCb)GetSym(mmModule, "MM_SetFinalBossDefeatedCb");

    // Combined Triforce Hunt goal seam (#136)
    SOH_SetComboGoal = (FnSetComboGoal)GetSym(sohModule, "SOH_SetComboGoal");
    MM_SetComboGoal = (FnSetComboGoal)GetSym(mmModule, "MM_SetComboGoal");
    SOH_ReadComboGoalCVars = (FnReadComboGoalCVars)GetSym(sohModule, "SOH_ReadComboGoalCVars");
    SOH_GetTriforcePieceCount = (FnGetTriforceCount)GetSym(sohModule, "SOH_GetTriforcePieceCount");
    MM_GetTriforcePieceCount = (FnGetTriforceCount)GetSym(mmModule, "MM_GetTriforcePieceCount");
    MM_ComboPausePlaytime = (FnVoidArgless)GetSym(mmModule, "MM_ComboPausePlaytime");
    MM_ComboResumePlaytime = (FnVoidArgless)GetSym(mmModule, "MM_ComboResumePlaytime");
    SOH_TriggerTriforceCredits = (FnTriggerTriforceCredits)GetSym(sohModule, "SOH_TriggerTriforceCredits");
    MM_TriggerTriforceCredits = (FnTriggerTriforceCredits)GetSym(mmModule, "MM_TriggerTriforceCredits");
    SOH_SetTriforceProgressCb = (FnSetTriforceProgressCb)GetSym(sohModule, "SOH_SetTriforceProgressCb");
    MM_SetTriforceProgressCb = (FnSetTriforceProgressCb)GetSym(mmModule, "MM_SetTriforceProgressCb");
    SOH_SetOtherTriforceCountCb = (FnSetOtherTriforceCountCb)GetSym(sohModule, "SOH_SetOtherTriforceCountCb");
    MM_SetOtherTriforceCountCb = (FnSetOtherTriforceCountCb)GetSym(mmModule, "MM_SetOtherTriforceCountCb");
    MM_GetOwlActivationFlags = (FnGetOwlFlags)GetSym(mmModule, "MM_GetOwlActivationFlags");
    MM_GetOwlWarpEntrance = (FnGetOwlWarpEntrance)GetSym(mmModule, "MM_GetOwlWarpEntrance");
    // Discord Rich Presence: each game's half of the state. A missing export just leaves that game at "In the menus".
    SOH_DiscordGetState = (ComboDiscordGetStateFn)GetSym(sohModule, "SOH_DiscordGetState");
    MM_DiscordGetState = (ComboDiscordGetStateFn)GetSym(mmModule, "MM_DiscordGetState");
    SOH_SetOwlFlagsProvider = (FnSetOwlFlagsProvider)GetSym(sohModule, "SOH_SetOwlFlagsProvider");
    SOH_SetOwlWarpEntranceProvider = (FnSetOwlWarpEntranceProvider)GetSym(sohModule, "SOH_SetOwlWarpEntranceProvider");

    // Starting game seam (#135) — OOT-side only; MM needs no setter (nothing there reads it).
    SOH_SetComboStartingGame = (FnSetComboStartingGame)GetSym(sohModule, "SOH_SetComboStartingGame");
    SOH_ReadComboStartingGameCVar = (FnReadComboStartingGameCVar)GetSym(sohModule, "SOH_ReadComboStartingGameCVar");
    // Games seam (ComboGames.h): optional, a missing export reads as combo.
    SOH_ReadComboGamesCVar = (FnReadComboGamesCVar)GetSym(sohModule, "SOH_ReadComboGamesCVar");
    SOH_SetComboGames = (FnSetComboGames)GetSym(sohModule, "SOH_SetComboGames");
    MM_SetComboGames = (FnSetComboGames)GetSym(mmModule, "MM_SetComboGames");
    SOH_SetComboLostWoodsLink = (FnSetInt)GetSym(sohModule, "SOH_SetComboLostWoodsLink");
    MM_SetComboLostWoodsLink = (FnSetInt)GetSym(mmModule, "MM_SetComboLostWoodsLink");
    SOH_SetComboCrossGate = (FnSetInt)GetSym(sohModule, "SOH_SetComboCrossGate");
    MM_SetComboCrossGate = (FnSetInt)GetSym(mmModule, "MM_SetComboCrossGate");
    SOH_SetComboBackToBackOptions = (FnSetOptions)GetSym(sohModule, "SOH_SetComboBackToBackOptions");
    MM_SetComboBackToBackOptions = (FnSetOptions)GetSym(mmModule, "MM_SetComboBackToBackOptions");

    // Shared Items seam — SOH_SetComboSharedItems is OOT-only (shapes the gen-time wallet force).
    SOH_SetComboSharedItems = (FnSetComboSharedItems)GetSym(sohModule, "SOH_SetComboSharedItems");
    // MM's mirror — mask-gated vendor pokes only; no gen-time effect. Missing export = fail-open (MM
    // keeps its 2ship defaults, never suppressed).
    MM_SetComboSharedItems = (FnSetComboSharedItems)GetSym(mmModule, "MM_SetComboSharedItems");
    SOH_ReadComboSharedCVars = (FnReadComboSharedCVars)GetSym(sohModule, "SOH_ReadComboSharedCVars");
    SOH_GetSharedTier = (FnGetSharedTier)GetSym(sohModule, "SOH_GetSharedTier");
    MM_GetSharedTier = (FnGetSharedTier)GetSym(mmModule, "MM_GetSharedTier");
    SOH_RaiseSharedTier = (FnRaiseSharedTier)GetSym(sohModule, "SOH_RaiseSharedTier");
    MM_RaiseSharedTier = (FnRaiseSharedTier)GetSym(mmModule, "MM_RaiseSharedTier");
    SOH_SetSharedChangedCb = (FnSetSharedChangedCb)GetSym(sohModule, "SOH_SetSharedChangedCb");
    MM_SetSharedChangedCb = (FnSetSharedChangedCb)GetSym(mmModule, "MM_SetSharedChangedCb");
    SOH_SetSharedTickCb = (FnSetSharedTickCb)GetSym(sohModule, "SOH_SetSharedTickCb");
    MM_SetSharedTickCb = (FnSetSharedTickCb)GetSym(mmModule, "MM_SetSharedTickCb");
    SOH_ComboSaveBatchBegin = (FnSaveBatch)GetSym(sohModule, "SOH_ComboSaveBatchBegin");
    SOH_ComboSaveBatchEnd = (FnSaveBatch)GetSym(sohModule, "SOH_ComboSaveBatchEnd");
    MM_ComboSaveBatchBegin = (FnSaveBatch)GetSym(mmModule, "MM_ComboSaveBatchBegin");
    MM_ComboSaveBatchEnd = (FnSaveBatch)GetSym(mmModule, "MM_ComboSaveBatchEnd");

    // Oracle exports
    Combo_SOH_Rando_Reset = (FnOracleVoid)GetSym(sohModule, "Combo_SOH_Rando_Reset");
    Combo_SOH_Rando_SetOwnedItems = (FnOracleSetItems)GetSym(sohModule, "Combo_SOH_Rando_SetOwnedItems");
    Combo_SOH_Rando_GetReachableChecks = (FnOracleGetChecks)GetSym(sohModule, "Combo_SOH_Rando_GetReachableChecks");
    Combo_SOH_Rando_PlaceItem = (FnOraclePlaceItem)GetSym(sohModule, "Combo_SOH_Rando_PlaceItem");
    Combo_SOH_Rando_GetPortalOpen = (FnOracleGetPortalOpen)GetSym(sohModule, "Combo_SOH_Rando_GetPortalOpen");
    Combo_MM_Rando_Reset = (FnOracleVoid)GetSym(mmModule, "Combo_MM_Rando_Reset");
    Combo_MM_Rando_SetOwnedItems = (FnOracleSetItems)GetSym(mmModule, "Combo_MM_Rando_SetOwnedItems");
    Combo_MM_Rando_GetReachableChecks = (FnOracleGetChecks)GetSym(mmModule, "Combo_MM_Rando_GetReachableChecks");
    Combo_MM_Rando_PlaceItem = (FnOraclePlaceItem)GetSym(mmModule, "Combo_MM_Rando_PlaceItem");
    Combo_MM_Rando_Restore = (FnOracleVoid)GetSym(mmModule, "Combo_MM_Rando_Restore");
    Combo_SOH_Rando_GetCrossOut = (FnOracleGetCrossOut)GetSym(sohModule, "Combo_SOH_Rando_GetCrossOut");
    Combo_MM_Rando_GetCrossOut = (FnOracleGetCrossOut)GetSym(mmModule, "Combo_MM_Rando_GetCrossOut");

    // OOT entrance-shuffle wiring (#90)
    SOH_ShuffleEntrancesForCombo = (FnShuffleEntrances)GetSym(sohModule, "SOH_ShuffleEntrancesForCombo");
    SOH_ReadComboEntranceCVars = (FnDumpData)GetSym(sohModule, "SOH_ReadComboEntranceCVars");
    SOH_DumpEntranceGraph = (FnDumpData)GetSym(sohModule, "SOH_DumpEntranceGraph");
    SOH_SetCrossEntrances = (FnTakeStr)GetSym(sohModule, "SOH_SetCrossEntrances");
    Combo_SOH_Rando_GetCrossExits = (FnDumpData)GetSym(sohModule, "Combo_SOH_Rando_GetCrossExits");
    MM_SetCrossEntrances = (FnTakeStr)GetSym(mmModule, "MM_SetCrossEntrances");
    Combo_MM_Rando_GetCrossExits = (FnDumpData)GetSym(mmModule, "Combo_MM_Rando_GetCrossExits");
    SOH_SetComboUnifiedInventory = (FnSetInt)GetSym(sohModule, "SOH_SetComboUnifiedInventory");
    SOH_SetComboFormLogicCredit = (FnSetInt)GetSym(sohModule, "SOH_SetComboFormLogicCredit");
    SOH_SetComboMasterQuestDungeons = (FnTakeStr)GetSym(sohModule, "SOH_SetComboMasterQuestDungeons");
    SOH_DumpComboMasterQuestDungeons = (FnDumpData)GetSym(sohModule, "SOH_DumpComboMasterQuestDungeons");
    SOH_SetComboMirrorStart = (void (*)(uint32_t))GetSym(sohModule, "SOH_SetComboMirrorStart");
    SOH_BottleShelfGetState = (FnShelfGet)GetSym(sohModule, "SOH_BottleShelfGetState");
    SOH_ComboSharedHealthEnabled = (int (*)(void))GetSym(sohModule, "SOH_ComboSharedHealthEnabled");
    SOH_ComboReleaseOnBossKillMode = (int (*)(void))GetSym(sohModule, "SOH_ComboReleaseOnBossKillMode");
    SOH_ReleaseRemainingChecks = (FnReleaseChecks)GetSym(sohModule, "SOH_ReleaseRemainingChecks");
    MM_ReleaseRemainingChecks = (FnReleaseChecks)GetSym(mmModule, "MM_ReleaseRemainingChecks");
    SOH_ReleaseForeignChecks = (FnReleaseForeignChecks)GetSym(sohModule, "SOH_ReleaseForeignChecks");
    MM_ReleaseForeignChecks = (FnReleaseForeignChecks)GetSym(mmModule, "MM_ReleaseForeignChecks");
    SOH_ReleaseAllRemainingChecks = (FnReleaseForeignChecks)GetSym(sohModule, "SOH_ReleaseAllRemainingChecks");
    MM_ReleaseAllRemainingChecks = (FnReleaseForeignChecks)GetSym(mmModule, "MM_ReleaseAllRemainingChecks");
    SOH_ReleaseNamedChecks = (FnReleaseNamedChecks)GetSym(sohModule, "SOH_ReleaseNamedChecks");
    MM_ReleaseNamedChecks = (FnReleaseNamedChecks)GetSym(mmModule, "MM_ReleaseNamedChecks");
    SOH_ComboHealthGetState = (FnShelfGet)GetSym(sohModule, "SOH_ComboHealthGetState");
    SOH_ComboHealthSetState = (FnShelfSet)GetSym(sohModule, "SOH_ComboHealthSetState");
    MM_ComboHealthGetState = (FnShelfGet)GetSym(mmModule, "MM_ComboHealthGetState");
    MM_ComboHealthSetState = (FnShelfSet)GetSym(mmModule, "MM_ComboHealthSetState");
    SOH_ComboAmmoAdd = (FnAmmoAdd)GetSym(sohModule, "SOH_ComboAmmoAdd");
    MM_ComboAmmoAdd = (FnAmmoAdd)GetSym(mmModule, "MM_ComboAmmoAdd");
    SOH_BottleShelfSetState = (FnShelfSet)GetSym(sohModule, "SOH_BottleShelfSetState");
    MM_BottleShelfGetState = (FnShelfGet)GetSym(mmModule, "MM_BottleShelfGetState");
    MM_BottleShelfSetState = (FnShelfSet)GetSym(mmModule, "MM_BottleShelfSetState");
    MM_DumpEntranceGraph = (FnDumpData)GetSym(mmModule, "MM_DumpEntranceGraph");
    MM_SetEntranceOverrides = (FnTakeStr)GetSym(mmModule, "MM_SetEntranceOverrides");
    SOH_DumpEntranceOverrides = (FnDumpData)GetSym(sohModule, "SOH_DumpEntranceOverrides");

    // Cross-game erase seam (issue #1)
    SOH_SetComboSaveIO = (FnSetComboSaveIO)GetSym(sohModule, "SOH_SetComboSaveIO");
    MM_SetComboSaveIO = (FnSetComboSaveIO)GetSym(mmModule, "MM_SetComboSaveIO");
    SOH_SetContainerIoStatsGetter = (FnSetContainerIoStatsGetter)GetSym(sohModule, "SOH_SetContainerIoStatsGetter");
    MM_SetContainerIoStatsGetter = (FnSetContainerIoStatsGetter)GetSym(mmModule, "MM_SetContainerIoStatsGetter");
    SOH_SetContainerWriterFrame = (FnSetContainerWriterFrame)GetSym(sohModule, "SOH_SetContainerWriterFrame");
    MM_SetContainerWriterFrame = (FnSetContainerWriterFrame)GetSym(mmModule, "MM_SetContainerWriterFrame");
    MM_SetComboLiveWriteRead = (FnSetComboLiveWriteRead)GetSym(mmModule, "MM_SetComboLiveWriteRead");
    SOH_LoadComboRando = (FnTakeStr)GetSym(sohModule, "SOH_LoadComboRando");
    MM_LoadComboRando = (FnTakeStr)GetSym(mmModule, "MM_LoadComboRando");
    SOH_SetCopyContainer = (FnSetCopyContainer)GetSym(sohModule, "SOH_SetCopyContainer");
    SOH_SetOutdatedSaveNotice = (FnSetOutdatedSaveNotice)GetSym(sohModule, "SOH_SetOutdatedSaveNotice");
    SOH_SetDeleteForeignSave = (FnSetDeleteForeignSave)GetSym(sohModule, "SOH_SetDeleteForeignSave");
    MM_SetDeleteForeignSave = (FnSetDeleteForeignSave)GetSym(mmModule, "MM_SetDeleteForeignSave");
    SOH_DeleteSaveFile = (FnDeleteSaveFile)GetSym(sohModule, "SOH_DeleteSaveFile");
    MM_DeleteSaveFile = (FnDeleteSaveFile)GetSym(mmModule, "MM_DeleteSaveFile");

    if (!MM_InitArchives) {
        ComboReportFatalBootError(std::string(twoShipDll) +
                                  " is missing a required Ship2Ship export (MM_InitArchives). It is not from the "
                                  "same build as Ship2Ship: reinstall the whole folder.");
        FreeDll(mmModule);
        FreeDll(sohModule);
        return 1;
    }

    // --- 2/3. Ensure BOTH ROM archives exist (ComboShip-owned unified extraction) ---
    // ComboShip needs an OoT ROM and an MM ROM. If either ROM archive is missing, create the shared
    // window from the bundled soh.o2r (SOH_InitWindowOnly — no ROM needed), then run comboui's
    // combo-owned extraction screen, which gathers BOTH ROMs and extracts them with progress bars.
    // The screen also offers an optional OoT Master Quest ROM (oot-mq.o2r) while it is open.
    // It returns false if the player quits or extraction fails -> we exit. When the archives are
    // present we skip this entirely and use the monolithic SOH_Init() fast path below.
    bool windowInitialized = false;
    // Capture BEFORE any window/config init: a fresh install (no ship2ship.json) gets the settings
    // import offer. (The Config ctor doesn't create the file, but capturing early stays robust.)
    const bool freshInstall = !ComboConfigExists();
    // Outdated ROM archives (another COMBO_EPOCH) are removed before the check below, so the one ROM Setup
    // re-extracts both. Left in place, an old oot.o2r would load as current (a combo boot never runs SoH's
    // RunExtract), and an old mm.o2r would only be caught by 2Ship's RunExtract inside the MM boot, which
    // removes it with no ROM Setup to offer. Both run before any Context exists, so no archive is open yet.
    const bool outdatedOot = SOH_RemoveOutdatedRomArchives != nullptr && SOH_RemoveOutdatedRomArchives() != 0;
    const bool outdatedMm = MM_RemoveOutdatedRomArchive != nullptr && MM_RemoveOutdatedRomArchive() != 0;
    if (outdatedOot || outdatedMm) {
        ComboLog::Info() << "[ComboShip] Outdated ROM archive(s) removed (OoT=" << outdatedOot << " MM=" << outdatedMm
                         << ") — they will be re-extracted.";
        // A removal the file system refused (a locked or read-only file) leaves the old archive to load as current,
        // and the game then crashes on the first resource it renamed.
        const bool oldOotLeft = outdatedOot && (OOTVanillaArchiveExists() || OOTMasterQuestArchiveExists());
        const bool oldMmLeft = outdatedMm && ComboDataExists("mm.o2r");
        if (oldOotLeft || oldMmLeft) {
            ComboReportFatalBootError(
                "An outdated ROM archive could not be deleted, so Ship2Ship cannot start on it. Close anything that "
                "uses the Ship2Ship folder, delete oot.o2r, oot-mq.o2r and mm.o2r there by hand, and start again. "
                "ROM Setup will extract them anew.");
            FreeDll(mmModule);
            FreeDll(sohModule);
            return 1;
        }
    }
    const bool needOot = !OOTVanillaArchiveExists();
    const bool needMm = !MMRomArchiveExists();
    if (needOot || needMm) {
        if (!SOH_InitWindowOnly || !SOH_FinishInit || !SOH_ValidateRom || !SOH_StartExtraction ||
            !SOH_GetExtractionProgress || !SOH_GetRomQuest || !MM_ValidateRom || !MM_StartExtraction ||
            !MM_GetExtractionProgress) {
            ComboReportFatalBootError("The game libraries lack the exports ROM Setup needs. They are not from the same "
                                      "build as Ship2Ship: reinstall the whole folder.");
            FreeDll(mmModule);
            FreeDll(sohModule);
            return 1;
        }
        ComboLog::Info() << "[ComboShip] ROM archive(s) missing (OoT=" << needOot << " MM=" << needMm
                         << ") — opening extraction screen.";
        SOH_InitWindowOnly(); // shared window + ImGui from soh.o2r; no ROM required
        windowInitialized = true;

        if (!comboUIModule) {
            comboUIModule = LoadDll(ComboModulePath(comboUiDll).c_str());
        }
        if (comboUIModule) {
            ComboUI_RunExtraction = (ComboFnRunExtraction)GetSym(comboUIModule, "ComboUI_RunExtraction");
        }
        if (!ComboUI_RunExtraction) {
            ComboReportFatalBootError(
                std::string(comboUiDll) +
                " cannot show ROM Setup (ComboUI_RunExtraction is "
                "missing). It is not from the same build as Ship2Ship: reinstall the whole folder.");
            ComboExitEarly(1);
        }

        ComboExtractCallbacks cb = {};
        cb.sohValidate = SOH_ValidateRom;
        cb.sohClassify = SOH_ClassifyRom;
        cb.sohStart = SOH_StartExtraction;
        cb.sohProgress = SOH_GetExtractionProgress;
        cb.sohNeeded = needOot ? 1 : 0;
        cb.sohMqNeeded = OOTMasterQuestArchiveExists() ? 0 : 1;
        cb.sohQuest = SOH_GetRomQuest;
        cb.mmValidate = MM_ValidateRom;
        cb.mmClassify = MM_ClassifyRom;
        cb.mmStart = MM_StartExtraction;
        cb.mmProgress = MM_GetExtractionProgress;
        cb.mmNeeded = needMm ? 1 : 0;

        if (!ComboUI_RunExtraction(&cb)) {
            ComboLog::Error() << "[ComboShip] Extraction cancelled or failed — exiting.";
            ComboExitEarly(1);
        }
        if (!OOTVanillaArchiveExists() || !MMRomArchiveExists()) {
            ComboReportFatalBootError(
                "The ROM archives are still missing after ROM Setup. Run Ship2Ship again to retry.");
            ComboExitEarly(1);
        }
        ComboLog::Info() << "[ComboShip] Extraction complete.";
    }

    // --- 3b. First-launch settings import (ComboShip-owned, issue 24) ---
    // Fresh install: offer to import an existing SoH/2Ship config (after extraction, ROMs first). The
    // window/config exist only post-SOH_InitWindowOnly, so we merge here (SoH wins) and apply to the
    // LIVE config before SOH_FinishInit's version updates. Optional — any missing piece skips it.
    if (freshInstall) {
        if (!windowInitialized && SOH_InitWindowOnly) {
            SOH_InitWindowOnly();
            windowInitialized = true;
        }
        if (!comboUIModule) {
            comboUIModule = LoadDll(ComboModulePath(comboUiDll).c_str());
        }
        if (comboUIModule && !ComboUI_RunSettingsImport) {
            ComboUI_RunSettingsImport = (ComboFnRunSettingsImport)GetSym(comboUIModule, "ComboUI_RunSettingsImport");
        }
        if (windowInitialized && ComboUI_RunSettingsImport && SOH_ApplyImportedConfig) {
            ComboSettingsImportCallbacks cb = {};
            cb.sohCheck = LauncherCheckShipConfig;
            cb.mmCheck = LauncherCheckShipConfig;
            cb.comboCheck = LauncherCheckComboShipConfig;
            ComboSettingsImportResult res = {};
            if (ComboUI_RunSettingsImport(&cb, &res) && res.action == 1) {
                nlohmann::json merged = nlohmann::json::object(), sohJson, mmJson;
                const bool haveCombo = LoadComboShipImport(res, merged); // ComboShip is the base (lowest priority)
                const bool haveMm = LoadImportFile(res.mmPath, ComboConfigTree::ConfigKind::Ship, mmJson);
                const bool haveSoh = LoadImportFile(res.sohPath, ComboConfigTree::ConfigKind::Ship, sohJson);
                // ConfigVersion tells OOT's updaters which migrations the imported CVars still need. Take it from
                // the SoH file, else from the ComboShip file (null if neither has one). A 2Ship version would
                // misdirect them, and none at all re-runs every updater over already-current settings.
                const auto versionKey = ComboConfigTree::kConfigVersionKey;
                nlohmann::json ootConfigVersion;
                if (const auto comboVersion = merged.find(versionKey); comboVersion != merged.end()) {
                    ootConfigVersion = *comboVersion;
                }
                if (haveSoh && sohJson.contains(versionKey)) {
                    ootConfigVersion = sohJson[versionKey];
                }
                if (haveMm) {
                    DeepMerge(merged, mmJson); // 2Ship overlays the ComboShip base
                }
                if (haveSoh) {
                    DeepMerge(merged, sohJson); // SoH overlays and wins on collisions
                }
                if (haveSoh || haveMm || haveCombo) {
                    merged.erase("Window"); // machine-specific
                    merged.erase(versionKey);
                    if (!ootConfigVersion.is_null()) {
                        merged[versionKey] = ootConfigVersion;
                    }
                    SOH_ApplyImportedConfig(merged.dump().c_str());
                    ComboLog::Info() << "[ComboShip] Settings imported (SoH=" << haveSoh << " MM=" << haveMm
                                     << " ComboShip=" << haveCombo << ").";
                }
            }
        }
    }

    // Wire the Anchor transport to the launcher-owned connection BEFORE SOH_Init(): OOT auto-enables
    // Anchor during init when the persisted "Enabled" CVar is set (OTRGlobals.cpp). If the connect
    // callback isn't registered yet, that auto-enable sets isEnabled without ever opening a socket,
    // wedging on "Connecting..." after a restart.
    if (SOH_SetAnchorSend && SOH_SetAnchorConnect && SOH_SetAnchorDisconnect) {
        SOH_SetAnchorSend(ComboAnchor::Send);
        SOH_SetAnchorConnect(ComboAnchor::Connect);
        SOH_SetAnchorDisconnect(ComboAnchor::Disconnect);
        ComboLog::Info() << "[ComboShip] OOT Anchor transport seam registered.";
    }
    if (MM_SetAnchorSend) {
        MM_SetAnchorSend(ComboAnchor::Send);
        ComboLog::Info() << "[ComboShip] MM Anchor transport seam registered.";
    }

    // Register the cross-game delivery dispatcher into both DLLs (issue #3). Done before SOH_Init so
    // a resumed save that immediately drains a queued foreign item has the route available.
    if (SOH_SetCrossDeliver)
        SOH_SetCrossDeliver(DeliverCrossItem);
    if (MM_SetCrossDeliver)
        MM_SetCrossDeliver(DeliverCrossItem);
    if (SOH_SetMarkForeignObtained)
        SOH_SetMarkForeignObtained(MarkForeignObtained);
    if (MM_SetMarkForeignObtained)
        MM_SetMarkForeignObtained(MarkForeignObtained);
    // A6: register the per-frame dormant-pump seam into both DLLs.
    if (SOH_SetPumpDormant)
        SOH_SetPumpDormant(PumpDormant);
    if (MM_SetPumpDormant)
        MM_SetPumpDormant(PumpDormant);
    ComboLog::Info() << "[ComboShip] Dormant co-op pump seams: soh=" << (SOH_SetPumpDormant && SOH_Anchor_PumpDormant)
                     << " mm=" << (MM_SetPumpDormant && MM_Anchor_PumpDormant);
    if (SOH_SetFinalBossDefeatedCb)
        SOH_SetFinalBossDefeatedCb(Combo_OnFinalBossDefeated);
    if (MM_SetFinalBossDefeatedCb)
        MM_SetFinalBossDefeatedCb(Combo_OnFinalBossDefeated);
    // #136: combined Triforce goal — progress pokes in, each game reads the other's count out.
    if (SOH_SetTriforceProgressCb)
        SOH_SetTriforceProgressCb(Combo_OnTriforceProgress);
    if (MM_SetTriforceProgressCb)
        MM_SetTriforceProgressCb(Combo_OnTriforceProgress);
    if (SOH_SetOtherTriforceCountCb)
        SOH_SetOtherTriforceCountCb(Combo_GetMmTriforceCount);
    if (MM_SetOtherTriforceCountCb)
        MM_SetOtherTriforceCountCb(Combo_GetOotTriforceCount);
    // Teleport songs: OOT's Song of Soaring looks at MM's owl statues through the launcher.
    if (SOH_SetOwlFlagsProvider)
        SOH_SetOwlFlagsProvider(Combo_GetMmOwlFlags);
    if (SOH_SetOwlWarpEntranceProvider)
        SOH_SetOwlWarpEntranceProvider(Combo_GetMmOwlWarpEntrance);
    // Shared Items: tier-changed pokes in, per-frame drain seam.
    if (SOH_SetSharedChangedCb)
        SOH_SetSharedChangedCb(Combo_OnSharedChanged);
    if (MM_SetSharedChangedCb)
        MM_SetSharedChangedCb(Combo_OnSharedChanged);
    if (SOH_SetSharedTickCb)
        SOH_SetSharedTickCb(Combo_SharedTick);
    if (MM_SetSharedTickCb)
        MM_SetSharedTickCb(Combo_SharedTick);
    if (SOH_SetCrossDeliver || MM_SetCrossDeliver) {
        ComboLog::Info() << "[ComboShip] Cross-game item delivery seam registered.";
    }
    // #164: combo Hint Tracker — both games report a hint the moment it displays.
    if (SOH_SetComboHintRevealCb)
        SOH_SetComboHintRevealCb(Combo_OnOotHintRevealed);
    if (MM_SetComboHintRevealCb)
        MM_SetComboHintRevealCb(Combo_OnMmHintRevealed);

    // --- 4. Initialize OOT game ---

    ComboLog::Info() << "[ComboShip] Initializing Ship of Harkinian (OOT)...";
    try {
        if (windowInitialized) {
            // Window already created for the extraction screen; finish the ROM-dependent init.
            SOH_FinishInit();
        } else {
            // Fast path: both ROM archives present, monolithic init (creates window + finishes).
            SOH_Init();
        }
    } catch (const std::exception& e) {
        ComboReportFatalBootError(std::string("Ship of Harkinian failed to start: ") + e.what());
        ComboExitEarly(1);
    } catch (...) {
        ComboReportFatalBootError("Ship of Harkinian failed to start (unknown error).");
        ComboExitEarly(1);
    }
    ComboLog::Info() << "[ComboShip] OOT initialized.";

    // ComboShip: load the combo-owned menu DLL and install the unified menu now that
    // OOT has created the shared Gui. comboui owns the menu for the whole process.
    // (It may already be loaded if the extraction screen ran — reuse that handle.)
    if (!comboUIModule) {
        comboUIModule = LoadDll(ComboModulePath(comboUiDll).c_str());
    }
    if (comboUIModule) {
        ComboUI_Register = (FnComboUIRegister)GetSym(comboUIModule, "ComboUI_Register");
        ComboUI_OnForegroundGame = (FnComboUIForeground)GetSym(comboUIModule, "ComboUI_OnForegroundGame");
        ComboUI_RestoreTrackerIntent = (FnComboUIRegister)GetSym(comboUIModule, "ComboUI_RestoreTrackerIntent");
        ComboUI_SetAnchorRosterProvider =
            (FnComboUISetRosterProvider)GetSym(comboUIModule, "ComboUI_SetAnchorRosterProvider");
        ComboUI_SetHintTrackerData = (FnComboUISetHintTrackerData)GetSym(comboUIModule, "ComboUI_SetHintTrackerData");
        ComboUI_SetComboComplete = (FnComboUISetInt)GetSym(comboUIModule, "ComboUI_SetComboComplete");
        if (ComboUI_SetAnchorRosterProvider)
            ComboUI_SetAnchorRosterProvider(&ComboAnchor::Combo_Anchor_GetRoster);
        ComboUI_SetNotesStore = (FnComboUISetNotesStore)GetSym(comboUIModule, "ComboUI_SetNotesStore");
        if (ComboUI_SetNotesStore)
            ComboUI_SetNotesStore(&Combo_GetNotes, &Combo_SetNotes);
        ComboUI_SetBackToBackStore = (FnComboUISetBackToBackStore)GetSym(comboUIModule, "ComboUI_SetBackToBackStore");
        if (ComboUI_SetBackToBackStore)
            ComboUI_SetBackToBackStore(&Combo_GetLoadedBackToBackOptions, &Combo_EditLoadedBackToBackOptions);
        ComboUI_SyncRandomizedCosmetics = (FnVoidArgless)GetSym(comboUIModule, "ComboUI_SyncRandomizedCosmetics");
        ComboUI_CosmeticsSyncGateEnabled = (FnComboUIGate)GetSym(comboUIModule, "ComboUI_CosmeticsSyncGateEnabled");
        ComboUI_ClaimGenRollSeed = (FnClaimGenRollSeed)GetSym(comboUIModule, "ComboUI_ClaimGenRollSeed");
        ComboUI_GetDiscordSettings = (FnComboUIDiscordSettings)GetSym(comboUIModule, "ComboUI_GetDiscordSettings");
        ComboUI_SetArchipelagoApi = (FnComboUISetArchipelagoApi)GetSym(comboUIModule, "ComboUI_SetArchipelagoApi");
        if (ComboUI_SetArchipelagoApi)
            ComboUI_SetArchipelagoApi(&g_apMenuApi);
        if (ComboUI_Register) {
            ComboUI_Register();
            ComboLog::Info() << "[ComboShip] comboui registered (unified menu installed).";
        } else {
            ComboLog::Warn() << "[ComboShip] WARNING: comboui.dll missing ComboUI_Register";
        }
    } else {
        ComboLog::Warn() << "[ComboShip] WARNING: failed to load comboui.dll (" << DllError() << ")";
    }

    // ComboShip: eagerly boot MM now (after OOT init) so the cross-world rando oracle runs against a
    // fully-initialized MM. Does one OOT->MM->OOT transition with MM's game loop skipped: hand the
    // foreground to MM (SOH_PrepareForTransition), boot MM without its loop (MM_BootForCombo), then
    // hand it back to OOT (MM_PrepareForTransition stops MM's audio; SOH_ResumeForeground re-activates
    // OOT's RM/audio/GUI). MM stays resident, so the first portal transition is a normal resume.
    bool mmEagerBooted = false;
    if (MM_BootForCombo && SOH_PrepareForTransition && MM_PrepareForTransition && SOH_ResumeForeground) {
        ComboLog::Info() << "[ComboShip] Eager MM boot: begin";
        SOH_PrepareForTransition(); // stop OOT audio + tear down OOT GUI (Context/RM kept alive)
        MM_BootForCombo();          // full MM init on the shared Context, MM's RM active, no loop
        MM_PrepareForTransition();  // stop MM's audio (MM started it during InitOTR)
        SOH_ResumeForeground();     // re-activate OOT's RM/audio/GUI as the foreground game
        mmEagerBooted = true;
        ComboLog::Info() << "[ComboShip] Eager MM boot: complete";
    } else {
        ComboLog::Warn() << "[ComboShip] Eager MM boot: required exports missing — oracle will be unavailable";
    }

    // ComboShip: OOT owns the foreground at startup — hide MM's (now-registered) tracker windows so
    // only OOT's Check/Item trackers can show. See combo/gui/ComboTrackerVisibility.cpp.
    Combo_SetForegroundGame(ComboRando::GAME_OOT);

    // --- 5. Register OOT callbacks ---
    // Note: MM_InitArchives (dormant archive pre-load) is skipped — Ship::ArchiveManager::Init
    // requires a live context which doesn't exist until MM_RunMain runs InitOTR().
    // Archives are loaded correctly when MM_RunGame is called after OOT exits.

    // ComboShip: register the window-driven generate-request handler.
    // Generation is window-driven; Sram_InitSave only forces QUEST_RANDOMIZER.
    if (SOH_SetOnComboGenerateRequestCallback) {
        SOH_SetOnComboGenerateRequestCallback(Combo_OnGenerateThreaded);
        ComboLog::Info() << "[ComboShip] Combo generate-request handler registered (threaded).";
    }
    // Share the single progress struct with soh.dll (read-only) and register the main-thread
    // finalize poll the file-select loop drives.
    if (SOH_SetComboProgressPtr)
        SOH_SetComboProgressPtr(&g_ComboProgress);
    if (SOH_SetOnComboFinalizeCallback)
        SOH_SetOnComboFinalizeCallback(Combo_PollFinalize);
    if (SOH_SetOnComboReloadCallback)
        SOH_SetOnComboReloadCallback(Combo_OnReloadRequest);

    // ComboShip: env-gated headless generate — COMBO_AUTOGEN_SEED=<seed> runs the cross-world
    // fill once at startup (timed) so fill changes are verifiable without driving the UI.
    if (const char* autogenSeed = std::getenv("COMBO_AUTOGEN_SEED")) {
        ComboLog::Info() << "[ComboShip] COMBO_AUTOGEN_SEED='" << autogenSeed << "' — running fill\n";
        auto t0 = std::chrono::steady_clock::now();
        Combo_OnGenerateRequest(autogenSeed, nullptr);
        g_GenerateBusy.store(false); // the synchronous path has no worker to clear it; the boot reload checks it
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        ComboLog::Info() << "[ComboShip] autogen fill finished in " << ms << " ms";
    }

    // ComboShip: env-gated cross-world generation TEST — COMBO_GENTEST=<count> generates <count>
    // seeds and asserts each is fully completable (every advancement item reachable from an empty
    // start across both games). Exits the process with the failure count so it can run in CI.
    if (const char* genTest = std::getenv("COMBO_GENTEST")) {
        int n = std::atoi(genTest);
        if (n <= 0)
            n = 20;
        uint32_t seedBase = 1;
        if (const char* b = std::getenv("COMBO_GENTEST_SEED_BASE")) {
            seedBase = static_cast<uint32_t>(std::strtoul(b, nullptr, 10));
        }
        int failures = RunComboGenTest(n, seedBase);
        ComboExitWithoutTeardown(failures == 0 ? 0 : 1);
    }

    // ComboShip: env-gated playthrough log — COMBO_PLAYTHROUGH=<seed> generates that seed and writes a
    // sphere-by-sphere "what you grab, in what order, until Ganon+Majora are both killable" log.
    if (const char* ptSeed = std::getenv("COMBO_PLAYTHROUGH")) {
        RunComboPlaythrough(std::string(ptSeed));
        ComboExitWithoutTeardown(0);
    }

    if (SOH_SetOnNewSaveCallback && MM_InitRandoSaveFile) {
        SOH_SetOnNewSaveCallback(Combo_OnOOTSaveInit);
        ComboLog::Info() << "[ComboShip] OOT new-save callback registered.";
    }

    if (SOH_SetSlotModeLabelCallback)
        SOH_SetSlotModeLabelCallback(Combo_SlotModeLabel);

    if (SOH_SetOnLoadSaveCallback && MM_LoadSaveForCombo) {
        SOH_SetOnLoadSaveCallback(Combo_OnOOTSaveLoad);
        ComboLog::Info() << "[ComboShip] OOT save-load callback registered.";
    }

    // Blank the Hint Tracker when OOT leaves a save (quit or reset to title).
    if (SOH_SetOnExitSaveCallback && ComboUI_SetHintTrackerData) {
        SOH_SetOnExitSaveCallback([](int) { ComboUI_SetHintTrackerData(-1, "", ""); });
    }

    if (SOH_SetOnSceneSwitchCallback) {
        SOH_SetOnSceneSwitchCallback(Combo_OnOOTSceneSwitch);
        ComboLog::Info() << "[ComboShip] OOT scene-switch callback registered.";
    }

    // Merged per-slot save container: mediate each game's per-slot save IO through the launcher.
    if (SOH_SetComboSaveIO)
        SOH_SetComboSaveIO(&Combo_ReadGameSave, &Combo_WriteGameSave);
    if (MM_SetComboSaveIO)
        MM_SetComboSaveIO(&Combo_ReadGameSave, &Combo_WriteGameSave);
    if (SOH_SetContainerIoStatsGetter)
        SOH_SetContainerIoStatsGetter(&Combo_GetContainerIoStats);
    if (MM_SetContainerIoStatsGetter)
        MM_SetContainerIoStatsGetter(&Combo_GetContainerIoStats);
    if (SOH_SetContainerWriterFrame)
        SOH_SetContainerWriterFrame(&Combo_ContainerWriterFrame);
    if (MM_SetContainerWriterFrame)
        MM_SetContainerWriterFrame(&Combo_ContainerWriterFrame);
    if (MM_SetComboLiveWriteRead)
        MM_SetComboLiveWriteRead(&Combo_ReadGameSaveForLiveWrite);
    if (SOH_SetCopyContainer)
        SOH_SetCopyContainer(&Combo_CopyContainer);
    // OOT owns the shared file-select; it polls for release-evicted slots and shows the outdated-save popup.
    if (SOH_SetOutdatedSaveNotice)
        SOH_SetOutdatedSaveNotice(&Combo_TakeEvictionNotice);

    // Cross-game erase seam (issue #1): erasing a save slot in either game wipes both saves.
    if (SOH_SetDeleteForeignSave)
        SOH_SetDeleteForeignSave(DeleteForeignSaveFromOOT);
    if (MM_SetDeleteForeignSave)
        MM_SetDeleteForeignSave(DeleteForeignSaveFromMM);

    // --- 6. Bidirectional game-switch loop ---
    // OOT boots first (SOH_RunMain), then each game's loop returns when it signals a switch:
    //   OOT sets g_PendingMMFileNum (Mask Shop) -> hand off / resume MM.
    //   MM sets g_pendingOOTReturn (Clock Tower) -> hand off / resume OOT.
    // The one-time per-process init (heaps/threads) runs only on the FIRST entry into each game;
    // subsequent entries resume the existing process on the shared context/window.

    enum ComboGame { GAME_OOT, GAME_MM };
    ComboGame current = GAME_OOT;
    bool ootBooted = false;
    // MM was already booted at startup (eager boot) — the first portal transition must RESUME MM,
    // not run MM_RunGame (which would re-run MM_RunMain on an already-initialized MM).
    bool mmBooted = mmEagerBooted;
    for (;;) {
        if (current == GAME_OOT) {
            g_PendingMMFileNum = -1;
            // Teleport songs: always drain MM's staged target; apply it only on a portal-kind return.
            if (MM_GetPendingCrossTarget && SOH_SetTargetEntrance) {
                const int t = MM_GetPendingCrossTarget();
                if (t >= 0 && g_mmReturnKind == 0) {
                    ComboLog::Info() << "[ComboShip] cross target -> OOT entrance 0x" << std::hex << t << std::dec
                                     << "\n";
                    SOH_SetTargetEntrance(t);
                }
            }
            if (!ootBooted) {
                ComboLog::Info() << "[ComboShip] OOT boot\n";
                SOH_RunMain(argc, argv);
                ootBooted = true;
            } else {
                ComboLog::Info() << "[ComboShip] OOT resume\n";
                Combo_HandOffToOot();
                if (SOH_ResumeGame)
                    SOH_ResumeGame();
            }
            if (g_PendingMMFileNum >= 0 && MM_RunGame) {
                if (SOH_PrepareForTransition)
                    SOH_PrepareForTransition();
                if (MM_NotifyComboTransition)
                    MM_NotifyComboTransition();
                if (MM_SetOnComboReturnCallback)
                    MM_SetOnComboReturnCallback(Combo_OnMMReturn);
                ComboAnchor::SetActiveGame(1);                // route Anchor to MM, activate MM's adapter
                Combo_SetForegroundGame(ComboRando::GAME_MM); // hide OOT trackers, show MM's
                if (g_PendingMMFileNum >= 0)
                    Combo_SetLastGame(g_PendingMMFileNum, ComboRando::GAME_MM);
                current = GAME_MM;
            } else {
                break;
            }
        } else {
            g_pendingOOTReturn = false;
            // MM's own boot/resume path loads this slot's save into gSaveContext.
            g_MmSaveInMemorySlot = g_PendingMMFileNum;
            // Teleport songs: arrive at the entrance OOT staged (Song of Soaring / combo_warp_mm), if any.
            if (SOH_GetPendingCrossTarget && MM_SetTargetEntrance) {
                const int t = SOH_GetPendingCrossTarget();
                if (t >= 0) {
                    ComboLog::Info() << "[ComboShip] cross target -> MM entrance 0x" << std::hex << t << std::dec
                                     << "\n";
                    MM_SetTargetEntrance(t);
                }
            }
            Combo_HandOffToMM(g_PendingMMFileNum);
            if (!mmBooted) {
                ComboLog::Info() << "[ComboShip] MM boot\n";
                MM_RunGame(g_PendingMMFileNum);
                mmBooted = true;
            } else {
                ComboLog::Info() << "[ComboShip] MM resume\n";
                if (MM_ResumeGame)
                    MM_ResumeGame(g_PendingMMFileNum);
            }
            if (g_pendingOOTReturn) {
                if (MM_PrepareForTransition)
                    MM_PrepareForTransition();
                if (SOH_NotifyComboReturn)
                    SOH_NotifyComboReturn();
                ComboAnchor::SetActiveGame(0);                 // route Anchor back to OOT, deactivate MM's adapter
                Combo_SetForegroundGame(ComboRando::GAME_OOT); // hide MM trackers, restore OOT's
                if (g_PendingMMFileNum >= 0) {
                    if (g_mmReturnKind == 0) {
                        // Portal return: the player is continuing in OOT, so that's where a reload goes.
                        // A reset or owl-save quit ends the session in MM — leave lastGame alone.
                        Combo_SetLastGame(g_PendingMMFileNum, ComboRando::GAME_OOT);
                    } else {
                        // Session over: MM's dormant gSaveContext is post-quit state, so force the next
                        // save-load to re-read it from the container (else the tracker peek shows junk).
                        g_MmSaveInMemorySlot = -1;
                    }
                }
                current = GAME_OOT;
            } else {
                break;
            }
        }
    }

    StartShutdownWatchdog();
    const auto saveWriteDeadline = std::chrono::steady_clock::now() + kSaveWriterShutdownBudget;
    // Closing the pipe clears the presence. Every wait of the worker is a fraction of a second, so this stops it well
    // inside the save writer's budget.
    ShutdownStage("Discord presence");
    g_discord.Stop();
    // Both game loops are done: put their saves on disk before a teardown step can hang and the watchdog ends the
    // process with them still unwritten. Saves made later in teardown are written by Combo_FinishSaveWrites.
    ShutdownStage("writing saves");
    ComboContainerIo::SharedWriter().Drain(saveWriteDeadline);
    // Teardown order is load-bearing: MM before SOH (MM holds a shared_ptr to the SHARED Context;
    // SOH's DeinitOTR releases the last ref, running ~Context here — saves geometry/config, destroys
    // the window). All thread-owners must be joined before the FreeDll calls (joining under the loader
    // lock deadlocks). std::cerr markers: spdlog dies mid-teardown. See docs/deviations/boot-shutdown.md.

    // Join the generate worker before unloading any game DLL it calls into — a still-joinable
    // std::thread would std::terminate() at static destruction, and the worker must not run past
    // the DLLs it touches.
    if (g_GenerateThread.joinable()) {
        g_ComboProgress.cancel.store(true); // worker polls this between DLL calls, so the join is short
        ShutdownStage("cancelling generate worker");
        const auto joinStart = std::chrono::steady_clock::now();
        g_GenerateThread.join();
        std::cerr << "[ComboShip] shutdown: generate worker joined ("
                  << std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - joinStart)
                         .count()
                  << " ms)" << std::endl;
    }

    // Stop the Anchor receive thread first: it calls into soh.dll exports, so it must be joined
    // while soh.dll is still mapped and before SOH_Deinit tears Anchor down.
    ShutdownStage("Anchor disconnect");
    if (std::getenv("COMBO_DEBUG_SHUTDOWN_HANG")) { // test harness only: a stuck teardown step, for the watchdog
        std::this_thread::sleep_for(std::chrono::seconds(60));
    }
    ComboAnchor::Shutdown();

    // ComboShip: the active-game gating zeroes the backgrounded game's tracker CVars. Restore both
    // games' remembered intent now, before SOH_Deinit's ~Context saves config — otherwise a game
    // that was backgrounded at exit would persist its tracker as "off". (comboui is still mapped.)
    if (ComboUI_RestoreTrackerIntent)
        ComboUI_RestoreTrackerIntent();

    if (MM_Deinit && mmBooted) {
        ShutdownStage("MM_Deinit");
        MM_Deinit();
    }
    ComboCloseLauncherLog(); // SOH_Deinit destroys the Context, and with it the logger
    if (SOH_Deinit) {
        ShutdownStage("SOH_Deinit");
        SOH_Deinit();
    }
    ShutdownStage("writing the last saves");
    Combo_FinishSaveWrites(saveWriteDeadline);
    ShutdownStage("deinit done, freeing comboui");
#ifdef _WIN32
    // ~Context destroyed lus's CrashHandler (and its filter is Context-dependent anyway);
    // install the late-crash filter for the FreeLibrary + CRT-exit window.
    SetUnhandledExceptionFilter(ComboLateCrashFilter);
#endif

    // --- 7. Cleanup ---

    if (comboUIModule)
        FreeDll(comboUIModule);
    ShutdownStage("comboui freed, freeing 2ship");
    FreeDll(mmModule);
    ShutdownStage("2ship freed, freeing soh");
    FreeDll(sohModule);
    ShutdownStage("soh freed, process exit (static destructors)");
    return 0;
}
