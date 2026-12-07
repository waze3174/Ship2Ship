cmake_minimum_required(VERSION 3.26.0 FATAL_ERROR)

project(Ship2Ship LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_C_STANDARD 23)

# ── Ship2Ship builds soh/2ship as SHARED DLLs (upstream builds them as exes), so MSVC emits DLL-boundary
#    warnings their exe build never sees — and soh's /WX (#6733) makes them hard errors (e.g. C4273
#    'inconsistent dll linkage' on the CRT floorf/ceilf forward-decls in OTRGlobals.cpp). Silence that
#    *class* only for the shared game targets; /WX still catches genuine issues (it caught a real
#    float->ImDrawFlags bug in our menu code). Combo-owned — no edits to the vendored CMake. We append
#    after soh's /WX (combo/ is add_subdirectory'd last), so /wd wins for these codes. See docs/UPSTREAM_MERGES.md.
if(MSVC)
    foreach(_combo_shared_target soh 2ship)
        if(TARGET ${_combo_shared_target})
            target_compile_options(${_combo_shared_target} PRIVATE
                /wd4273   # inconsistent dll linkage (CRT fns re-declared in a DLL TU)
                /wd4251   # needs to have dll-interface to be used by clients (STL in exported class)
                /wd4275   # non dll-interface class used as base for dll-interface class
            )
        endif()
    endforeach()
endif()

# ─── comboui.dll: combo-owned unified settings menu (links libultraship + ImGui) ───
set(COMBOUI_SOURCES
    gui/ComboMenu.cpp
    gui/ComboMenuModel.cpp
    gui/ComboWidgetRender.cpp
    gui/ComboResolutionEditor.cpp
    gui/ComboWidgetStyle.cpp
    gui/ComboExtractScreen.cpp
    gui/ComboSettingsImportScreen.cpp
    gui/ComboTrackerVisibility.cpp
    gui/ComboTrackerBridge.cpp
    gui/ComboTrackerSwap.cpp
    gui/ComboAudioBridge.cpp
    gui/ComboAnchorRoomWindow.cpp
    gui/ComboNotesWindow.cpp
    gui/ComboHintTracker.cpp
    gui/ComboTimersWindow.cpp
    gui/ComboCosmeticsSync.cpp
    gui/ComboSettingsLink.cpp
    gui/ComboBothGames.cpp
    gui/ComboCrossGamePanels.cpp
    gui/ComboMenuNav.cpp
    gui/ComboBackToBackPanel.cpp
    gui/ComboPlayPreset.cpp
    gui/ComboPresets.cpp
    gui/ComboPresetsPanel.cpp
    gui/ComboConfigImport.cpp
    gui/ComboConfigImportPanel.cpp
    gui/ComboBottleShelfWindow.cpp
    gui/ComboDiscordPanel.cpp
    gui/ComboArchipelagoPanel.cpp
    gui/ComboArchipelagoConsole.cpp
    gui/ComboApYamlExportPanel.cpp
)
# The apworld's option schema as bytes, for the Randomizer tab's YAML export (and comborando's, and the tests').
include(CMake/ComboApOptionsSchemaData.cmake)
add_library(comboui SHARED ${COMBOUI_SOURCES})
set_target_properties(comboui PROPERTIES PREFIX "")
# ImGui's std::string InputText helper ships in the fetched tree but not in libultraship's ImGui
# target. GetProperties re-exports imgui_SOURCE_DIR here (FetchContent ran in libultraship's scope).
include(FetchContent)
FetchContent_GetProperties(ImGui)
target_sources(comboui PRIVATE ${imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp)
# ComboShip: deploy comboui.dll directly into the shared runtime dir (x64/<config>),
# matching how soh/2ship set their own RUNTIME_OUTPUT_DIRECTORY. Without this, a
# per-target `--target comboui` build lands in build/x64/combo/<config> and never
# reaches the exe's load path until the Ship2Ship exe is rebuilt — a stale-DLL trap.
set_target_properties(comboui PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY_DEBUG   "${CMAKE_SOURCE_DIR}/x64/Debug"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_SOURCE_DIR}/x64/Release"
    ARCHIVE_OUTPUT_DIRECTORY_DEBUG   "${CMAKE_SOURCE_DIR}/x64/Debug"
    ARCHIVE_OUTPUT_DIRECTORY_RELEASE "${CMAKE_SOURCE_DIR}/x64/Release"
)
# ComboShip Linux: same hidden-visibility rule as soh/2ship (see their CMakeLists) — only the
# ComboUI_* ABI (COMBO_EXPORT) is resolvable process-wide. RUNTIME_OUTPUT_DIRECTORY above doesn't
# govern shared libs on Unix; comboui.so lands beside the Ship2Ship executable by default here.
if (NOT MSVC)
    target_compile_options(comboui PRIVATE -fvisibility=hidden -fvisibility-inlines-hidden)
    target_link_libraries(comboui PRIVATE ${CMAKE_DL_LIBS}) # Combo_ResolveSym uses dlsym
endif()
target_compile_definitions(comboui PRIVATE COMBO_BUILD)
target_include_directories(comboui PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/menu
    ${CMAKE_CURRENT_SOURCE_DIR}/../libultraship/include
    # portable-file-dialogs.h for the non-Windows ROM picker (ComboExtractScreen.cpp) — the
    # header soh's own extractor vendors, not an soh include: comboui stays soh-independent.
    ${CMAKE_CURRENT_SOURCE_DIR}/../soh/soh/Extractor
)
target_link_libraries(comboui PRIVATE libultraship combo_ap_options_schema_data)
target_compile_definitions(comboui PRIVATE COMBO_SHIP2SHIP_VERSION="${SHIP2SHIP_VERSION}")
# ComboMenu.cpp opens the co-op diagnostics folder via ShellExecuteW.
if(WIN32)
    target_link_libraries(comboui PRIVATE shell32)
endif()
add_dependencies(comboui libultraship)

# Source files
set(COMBO_SOURCES
    ComboShip.cpp
    ComboNetKeepAlive.cpp # co-op hardening: TCP keepalive on the Anchor socket
    discord/DiscordPresence.cpp
)
# Discord Rich Presence talks to the desktop app over a named pipe (Windows) or a Unix domain socket (Linux, macOS);
# neither needs more than the system libraries.
if(CMAKE_SYSTEM_NAME STREQUAL "Windows")
    list(APPEND COMBO_SOURCES discord/DiscordIpcWin.cpp)
else()
    list(APPEND COMBO_SOURCES discord/DiscordIpcPosix.cpp)
endif()

# The Archipelago client's network libraries and its one translation unit (net/ComboArchipelago.cpp), as an object library.
include(CMake/ComboArchipelago.cmake)

# Create executable
add_executable(Ship2Ship ${COMBO_SOURCES})
target_link_libraries(Ship2Ship PRIVATE ship2ship_apclient)

# Portable relative-include fix: MSVC VS generator implicitly adds the source file's directory,
# but Ninja/Unix builds do not. Explicitly add the combo source dir so that includes like
# "rando/CrossForeign.h" resolve on all generators.
target_include_directories(Ship2Ship PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# nlohmann/json is used by combo/rando/CrossForeign.h (header-only, pulled transitively through vcpkg)
find_package(nlohmann_json REQUIRED)
target_link_libraries(Ship2Ship PRIVATE nlohmann_json::nlohmann_json ${CMAKE_DL_LIBS})

# COMBO_RELEASE_VERSION: launcher-only gate for combosave compat (the games don't gate, so no macro there).
target_compile_definitions(Ship2Ship PRIVATE COMBO_RELEASE_VERSION="${COMBO_RELEASE_VERSION}")
# SHIP2SHIP_VERSION is display only; Discord Rich Presence shows it as the image's hover text.
target_compile_definitions(Ship2Ship PRIVATE COMBO_SHIP2SHIP_VERSION="${SHIP2SHIP_VERSION}")

# Ship2Ship owns the persistent Anchor network connection (Phase 1), so it links SDL_net directly.
# Mirrors soh's linkage (SDL2_net::SDL2_net-static on the static-md triplet, plain otherwise). We do
# NOT link SDL2main here — Ship2Ship provides its own main().
find_package(SDL2 REQUIRED)
find_package(SDL2_net REQUIRED)
# SDL2_net before SDL2: a static libSDL2_net.a needs SDL2 symbols resolved by what FOLLOWS it on
# the link line, and Linux's default --as-needed would otherwise drop the earlier libSDL2.so.
if(TARGET SDL2_net::SDL2_net-static)
    target_link_libraries(Ship2Ship PRIVATE SDL2_net::SDL2_net-static SDL2::SDL2)
else()
    target_link_libraries(Ship2Ship PRIVATE SDL2_net::SDL2_net SDL2::SDL2)
endif()
# ComboNetKeepAlive.cpp calls setsockopt/WSAIoctl directly (SDL2_net only links Winsock privately).
if(WIN32)
    target_link_libraries(Ship2Ship PRIVATE ws2_32)
endif()

# Add dependencies to ensure games are built first
add_dependencies(Ship2Ship
    soh
    2ship
    libultraship
    comboui
)

# ComboShip: standalone HEADLESS cross-world seed generator/validator (combo/ComboRandoHeadless.cpp).
# Loads soh.dll/2ship.dll at runtime and drives the rando-only headless init + cross-world fill — no
# window, ResourceManager, audio, or Ship2Ship.exe boot. Console tool; links only nlohmann_json since
# CrossWorldRando.h is header-only. Run from x64/<config> (next to the game DLLs).
# EXCLUDE_FROM_ALL: a dev/validation tool most builders don't need, so it's kept out of the default
# build entirely — build it explicitly with `cmake --build <dir> --target comborando` when wanted.
add_executable(comborando EXCLUDE_FROM_ALL ComboRandoHeadless.cpp)
target_include_directories(comborando PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(comborando PRIVATE nlohmann_json::nlohmann_json combo_ap_options_schema_data ${CMAKE_DL_LIBS})
# The identity `comborando --oracle` reports in hello.
target_compile_definitions(comborando PRIVATE
    COMBO_SHIP2SHIP_VERSION="${SHIP2SHIP_VERSION}"
    COMBO_RELEASE_VERSION="${COMBO_RELEASE_VERSION}"
    COMBO_SOH_PIN="${COMBO_SOH_SHORT}"
    COMBO_MM_PIN="${COMBO_MM_SHORT}")
add_dependencies(comborando soh 2ship)
if(CMAKE_SYSTEM_NAME STREQUAL "Windows")
    set_target_properties(comborando PROPERTIES
        OUTPUT_NAME "comborando"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_SOURCE_DIR}/x64/Debug"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_SOURCE_DIR}/x64/Release"
    )
endif()

# ComboShip co-op: unit tests for the launcher's pure Anchor logic (combo/net/, header-only). Needs
# neither game DLL nor SDL, only nlohmann_json, so it builds in seconds. EXCLUDE_FROM_ALL like
# comborando; the Linux CI job builds and runs it before the game targets (exit code = verdict).
add_executable(combo_anchor_tests EXCLUDE_FROM_ALL
    tests/ComboAnchorTestsMain.cpp
    tests/ComboAnchorOutboxTest.cpp
    tests/ComboAnchorDeliveryTest.cpp
    tests/ComboAnchorMmFlagsTest.cpp
)
target_include_directories(combo_anchor_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(combo_anchor_tests PRIVATE nlohmann_json::nlohmann_json)

# Unit tests for the Discord Rich Presence formatter, framing and socket paths: pure header code, no Discord needed.
# EXCLUDE_FROM_ALL like comborando: build with `cmake --build <dir> --target comboDiscordTest`, then run the exe.
add_executable(comboDiscordTest EXCLUDE_FROM_ALL discord/tests/DiscordActivityTest.cpp)
target_include_directories(comboDiscordTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(comboDiscordTest PRIVATE nlohmann_json::nlohmann_json)

# Unit tests for the back-to-back mode's pure rules (options, mode storage, item locks): header code, no game DLL.
# EXCLUDE_FROM_ALL like comborando: build with `cmake --build <dir> --target comboBackToBackTest`, then run the exe.
add_executable(comboBackToBackTest EXCLUDE_FROM_ALL tests/ComboBackToBackTest.cpp)
target_include_directories(comboBackToBackTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(comboBackToBackTest PRIVATE nlohmann_json::nlohmann_json)

# Unit tests for the Archipelago oracle protocol (ComboOracleServer.h) against fake logic oracles: header code, no game
# DLL. Build with `cmake --build <dir> --target comboOracleServerTest`, then run the exe.
add_executable(comboOracleServerTest EXCLUDE_FROM_ALL tests/ComboOracleServerTest.cpp)
target_include_directories(comboOracleServerTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(comboOracleServerTest PRIVATE nlohmann_json::nlohmann_json)

# Unit tests for the Archipelago slot seed (ComboApSeed.h) and the foreign kind it adds (CrossForeign.h): header code, no
# game DLL. Build with `cmake --build <dir> --target comboApSeedTest`, then run the exe.
add_executable(comboApSeedTest EXCLUDE_FROM_ALL tests/ComboApSeedTest.cpp)
target_include_directories(comboApSeedTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(comboApSeedTest PRIVATE nlohmann_json::nlohmann_json)

# Loads Archipelago slot seeds through the game's own loaders (no game DLL): `comboApSeedCheck <seed.json>...`.
add_executable(comboApSeedCheck EXCLUDE_FROM_ALL tests/ComboApSeedCheck.cpp)
target_include_directories(comboApSeedCheck PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(comboApSeedCheck PRIVATE nlohmann_json::nlohmann_json)

# Unit tests for the Archipelago client's bookkeeping (net/ComboApSync.h): header code, no game DLL and no network. Build
# with `cmake --build <dir> --target comboApSyncTest`, then run the exe.
add_executable(comboApSyncTest EXCLUDE_FROM_ALL tests/ComboApSyncTest.cpp)
target_include_directories(comboApSyncTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(comboApSyncTest PRIVATE nlohmann_json::nlohmann_json)

# Unit tests for the Archipelago console's text model (net/ComboApConsole.h, net/ComboApConsoleInput.h): how server messages
# render, the scrollback, wrapping, typed input. Header code, no game DLL and no network. Build with
# `cmake --build <dir> --target comboApConsoleTest`, then run the exe.
add_executable(comboApConsoleTest EXCLUDE_FROM_ALL tests/ComboApConsoleTest.cpp)
target_include_directories(comboApConsoleTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# Unit tests for the server's hints (net/ComboApHints.h): parsing, wording and what a new list makes news of. Header code, no
# game DLL and no network. Build with `cmake --build <dir> --target comboApServerHintsTest`, then run the exe.
add_executable(comboApServerHintsTest EXCLUDE_FROM_ALL tests/ComboApServerHintsTest.cpp)
target_include_directories(comboApServerHintsTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(comboApServerHintsTest PRIVATE nlohmann_json::nlohmann_json)

# The real Archipelago client over a fake game, for scripts/ap/client_e2e.py (a local Archipelago server): `comboApClientHarness
# --slot <name> --seed-name <room>`, commands on stdin. See tests/ComboApClientHarness.cpp.
add_executable(comboApClientHarness EXCLUDE_FROM_ALL tests/ComboApClientHarness.cpp)
target_include_directories(comboApClientHarness PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(comboApClientHarness PRIVATE ship2ship_apclient)

# Unit tests for the Archipelago YAML export (rando/ComboApYamlExport.h) against the apworld's own option schema, and the
# exporter the Python round trip (scripts/ap/test_yaml_export.py) drives: header code, no game DLL. Build with
# `cmake --build <dir> --target comboApYamlExportTest`, then run the exe.
add_executable(comboApYamlExportTest EXCLUDE_FROM_ALL tests/ComboApYamlExportTest.cpp)
target_include_directories(comboApYamlExportTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(comboApYamlExportTest PRIVATE nlohmann_json::nlohmann_json combo_ap_options_schema_data)
# --export writes what the game's Export button would, so it takes the game's version.
target_compile_definitions(comboApYamlExportTest PRIVATE COMBO_SHIP2SHIP_VERSION="${SHIP2SHIP_VERSION}")

# Unit tests for the release-on-boss-kill setting's rules (ComboRelease.h): which games a kill releases per mode, across a
# reload, and what the collecting half leaves alone in an Archipelago seed. Header code, no game DLL. Build with
# `cmake --build <dir> --target comboReleaseTest`, then run the exe.
add_executable(comboReleaseTest EXCLUDE_FROM_ALL tests/ComboReleaseTest.cpp)
target_include_directories(comboReleaseTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/tests)

# Unit tests for the cross-game playthrough walk and the requiredness pare-down (ComboPlaythrough.h) against fake logic
# oracles: header code, no game DLL. Build with `cmake --build <dir> --target comboPlaythroughTest`, then run the exe.
add_executable(comboPlaythroughTest EXCLUDE_FROM_ALL tests/ComboPlaythroughTest.cpp)
target_include_directories(comboPlaythroughTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(comboPlaythroughTest PRIVATE nlohmann_json::nlohmann_json)

# Unit tests for the in-game hints of an Archipelago slot (CrossHints.h, and the pare-down's start items in
# ComboPlaythrough.h): header code, no game DLL. Build with `cmake --build <dir> --target comboApHintsTest`, then run the exe.
add_executable(comboApHintsTest EXCLUDE_FROM_ALL tests/ComboApHintsTest.cpp)
target_include_directories(comboApHintsTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(comboApHintsTest PRIVATE nlohmann_json::nlohmann_json)

# Unit tests for which slot each game's shared health state belongs to (ComboSharedHealthSlots.h): header code, no
# game DLL. Build with `cmake --build <dir> --target comboSharedHealthSlotsTest`, then run the exe.
add_executable(comboSharedHealthSlotsTest EXCLUDE_FROM_ALL tests/ComboSharedHealthSlotsTest.cpp)
target_include_directories(comboSharedHealthSlotsTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# Unit tests for the shared health bar's heart tally (ComboSharedHealth.h): header code, no game DLL. libultraship's
# headers only for the CVar declaration, which the tested code never calls. Build with
# `cmake --build <dir> --target comboSharedHealthTest`, then run the exe.
add_executable(comboSharedHealthTest EXCLUDE_FROM_ALL tests/ComboSharedHealthTest.cpp)
target_include_directories(comboSharedHealthTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../libultraship/include
)
target_link_libraries(comboSharedHealthTest PRIVATE nlohmann_json::nlohmann_json)

# Unit tests for the launcher's log buffer (ComboLauncherLog.h): header code, no game DLL. Build with
# `cmake --build <dir> --target comboLauncherLogTest`, then run the exe.
add_executable(comboLauncherLogTest EXCLUDE_FROM_ALL tests/ComboLauncherLogTest.cpp)
target_include_directories(comboLauncherLogTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# Unit tests for loading an OoT save written during a scene's own cutscene (rando/ComboSaveCutscene.h): header code, no
# game DLL. Build with `cmake --build <dir> --target comboSaveCutsceneTest`, then run the exe.
add_executable(comboSaveCutsceneTest EXCLUDE_FROM_ALL tests/ComboSaveCutsceneTest.cpp)
target_include_directories(comboSaveCutsceneTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# Unit tests for an MM save written during the moon crash (rando/ComboMoonCrashSave.h): header code, no game DLL. Build
# with `cmake --build <dir> --target comboMoonCrashSaveTest`, then run the exe.
add_executable(comboMoonCrashSaveTest EXCLUDE_FROM_ALL tests/ComboMoonCrashSaveTest.cpp)
target_include_directories(comboMoonCrashSaveTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# Windows-specific settings
if(CMAKE_SYSTEM_NAME STREQUAL "Windows")
    # Icon + version info for Ship2Ship.exe; the version is SHIP2SHIP_VERSION padded to 4 parts.
    string(REGEX MATCHALL "[0-9]+" COMBO_RC_VERSION_PARTS "${SHIP2SHIP_VERSION}")
    list(APPEND COMBO_RC_VERSION_PARTS 0 0 0 0)
    list(SUBLIST COMBO_RC_VERSION_PARTS 0 4 COMBO_RC_VERSION_PARTS)
    list(JOIN COMBO_RC_VERSION_PARTS "," COMBO_RC_VERSION_COMMAS)
    set(COMBO_RC_ICON "${CMAKE_CURRENT_SOURCE_DIR}/windows/Ship2Ship.ico")
    configure_file(windows/ComboShip.rc.in ${CMAKE_CURRENT_BINARY_DIR}/Ship2Ship.rc @ONLY)
    target_sources(Ship2Ship PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/Ship2Ship.rc)

    # ComboShip: build the exe straight into the shared runtime dir (x64/<config>), matching how the
    # game DLLs (soh/2ship/libultraship/comboui) set their own output dir. x64/<config> is then the
    # SINGLE deploy location — the exe and every DLL already land here, so there is no second copy in
    # the per-target build tree (build/x64/combo/<config>) to go stale and cause a stale-DLL launch.
    set_target_properties(Ship2Ship PROPERTIES
        OUTPUT_NAME "Ship2Ship"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG   "${CMAKE_SOURCE_DIR}/x64/Debug"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_SOURCE_DIR}/x64/Release"
    )

    # Release: no console window (kept in Debug for logs). Same /SUBSYSTEM:WINDOWS soh uses; soh relies
    # on SDL2main for WinMain, but Ship2Ship has its own main() (see above), so /ENTRY:mainCRTStartup
    # keeps it. Errors still persist to *_extract_error.log.
    if(MSVC)
        target_link_options(Ship2Ship PRIVATE
            $<$<CONFIG:Release>:/SUBSYSTEM:WINDOWS;/ENTRY:mainCRTStartup>)
    endif()
else()
    # ComboShip Linux/macOS: the games' shared objects land in their own build dirs; mirror the
    # Windows single-deploy-dir layout by symlinking them beside the launcher, whose loader dlopens
    # ./libsoh.so etc. from its own directory (cwd == exe dir at runtime). Symlinks, not copies:
    # a copy staged by Ship2Ship's POST_BUILD goes stale when only a game lib rebuilds (Ship2Ship
    # doesn't relink for that) — the same stale-module trap the Windows output-dir pinning avoids.
    add_custom_command(TARGET Ship2Ship POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E create_symlink $<TARGET_FILE:soh>
            $<TARGET_FILE_DIR:Ship2Ship>/$<TARGET_FILE_NAME:soh>
        COMMAND ${CMAKE_COMMAND} -E create_symlink $<TARGET_FILE:2ship>
            $<TARGET_FILE_DIR:Ship2Ship>/$<TARGET_FILE_NAME:2ship>
        COMMAND ${CMAKE_COMMAND} -E create_symlink $<TARGET_FILE:libultraship>
            $<TARGET_FILE_DIR:Ship2Ship>/$<TARGET_FILE_NAME:libultraship>
    )
endif()

# The CA roots wss:// falls back on (combo/net/ComboApTls.h) sit beside the exe, where the launcher looks for them.
add_custom_command(TARGET Ship2Ship POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${SHIP2SHIP_CA_BUNDLE} $<TARGET_FILE_DIR:Ship2Ship>/cacert.pem
)

# The exe and every game module land in one deploy dir (x64/<config> on Windows via the output-dir
# pinning above; the combo build dir elsewhere via the module copies above), so only the asset
    # tree and the PORT/custom .o2r archives need deploying. $<TARGET_FILE_DIR:Ship2Ship> == x64/<config>,
    # so this is config-correct for Debug AND Release.
    #
    # Extractor assets, one flat assets/ tree for BOTH extractors: soh's Torch ymls (config.yml + per-
    # version dirs) and mm's ZAPD extractor + xml dirs. No names overlap.
    # Clear the destination assets/ FIRST: copy_directory merges and never deletes, so a file
    # renamed/removed upstream (e.g. mm object_rs -> object_rsn) would leave a STALE .xml that ZAPD then
    # fails on ("Raw data size: 0x0", reached EOF). Clearing makes the source tree authoritative each
    # build. (The user's ROM/port archives live in the dir root, NOT under assets/, so this is safe.)
    # See docs/merges/2026-06-20.md.
    add_custom_command(TARGET Ship2Ship POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E rm -rf $<TARGET_FILE_DIR:Ship2Ship>/assets
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_SOURCE_DIR}/soh/assets/yml
            $<TARGET_FILE_DIR:Ship2Ship>/assets
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_SOURCE_DIR}/mm/assets/extractor
            $<TARGET_FILE_DIR:Ship2Ship>/assets
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_SOURCE_DIR}/mm/assets/xml
            $<TARGET_FILE_DIR:Ship2Ship>/assets/xml
    )

    # PORT/custom .o2r deploy — guarded so a missing archive doesn't fail the build (see comment above).
    # copy_if_different aborts if the source is absent; only emit these commands when the files exist at
    # configure time. A dev who has run GenerateSohOtr/Generate2ShipOtr has them; the compile-only CI
    # gate has neither and skips this block. If CI later generates the .o2r, reconfigure picks them up.
    if(EXISTS "${CMAKE_SOURCE_DIR}/soh/soh.o2r")
        add_custom_command(TARGET Ship2Ship POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${CMAKE_SOURCE_DIR}/soh/soh.o2r $<TARGET_FILE_DIR:Ship2Ship>/soh.o2r
        )
    else()
        message(STATUS "ComboShip: soh/soh.o2r not found — skipping .o2r deploy (run GenerateSohOtr to produce it).")
    endif()
    if(EXISTS "${CMAKE_SOURCE_DIR}/mm/2ship.o2r")
        add_custom_command(TARGET Ship2Ship POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${CMAKE_SOURCE_DIR}/mm/2ship.o2r $<TARGET_FILE_DIR:Ship2Ship>/2ship.o2r
        )
    else()
        message(STATUS "ComboShip: mm/2ship.o2r not found — skipping .o2r deploy (run Generate2ShipOtr to produce it).")
    endif()

# ─── macOS ──────────────────────────────────────────────────────────────────────────────────────
# Everything the ELF port already handles is deliberately absent here: hidden visibility and the
# COMBO_EXPORT ABI (soh/mm/comboui CMakeLists) apply to Mach-O unchanged and remove the need for a
# -exported_symbols_list, the module symlink staging above works as-is, and the lib* prefix on
# libsoh.dylib / lib2ship.dylib matches what ComboShip.cpp dlopens. Only these three are Darwin-only.
if(APPLE)
    # RPATH. On Linux the AppImage's AppRun sets LD_LIBRARY_PATH (combo/linux/AppRun, which notes
    # the built libraries carry no usable RUNPATH); macOS has no equivalent — SIP strips
    # DYLD_LIBRARY_PATH from a Finder launch — so the search path has to be baked into the images.
    # Each module reaches its siblings through @loader_path and the exe through @executable_path,
    # so one flat directory works both in the build tree and inside a .app's Contents/MacOS.
    foreach(_combo_mod soh 2ship comboui libultraship)
        if(TARGET ${_combo_mod})
            set_target_properties(${_combo_mod} PROPERTIES
                BUILD_WITH_INSTALL_RPATH FALSE
                BUILD_RPATH "@loader_path"
                INSTALL_RPATH "@loader_path")
        endif()
    endforeach()
    foreach(_combo_exe Ship2Ship comborando)
        if(TARGET ${_combo_exe})
            set_target_properties(${_combo_exe} PROPERTIES
                BUILD_WITH_INSTALL_RPATH FALSE
                BUILD_RPATH "@executable_path"
                INSTALL_RPATH "@executable_path")
        endif()
    endforeach()

    # Apple frameworks for soh's own ObjC++ TU (DarwinSpeechSynthesizer.mm -> AVSpeechSynthesizer,
    # NSString, and the objc runtime Foundation pulls in). libultraship links these too, but
    # PRIVATE — which is why upstream never needed this: there libultraship is STATIC, so its
    # PRIVATE deps still propagate to whatever links it. Ship2Ship builds it SHARED (COMBO_BUILD),
    # and a shared library resolves its own PRIVATE deps and propagates nothing, leaving soh with
    # undefined _OBJC_CLASS_$_AVSpeechSynthesizer at link.
    if(TARGET soh)
        find_library(COMBO_FOUNDATION Foundation REQUIRED)
        find_library(COMBO_AVFOUNDATION AVFoundation REQUIRED)
        target_link_libraries(soh PRIVATE ${COMBO_FOUNDATION} ${COMBO_AVFOUNDATION})
    endif()

    # SDL controller mapping database. soh/mm only INSTALL this (into the package), so a plain dev
    # build never gets it and libultraship logs "Failed to add SDL game controller mappings from
    # ./gamecontrollerdb.txt" on every launch, leaving anything not covered by SDL's built-in
    # mappings unusable. Deploy it beside the exe like the rest of the runtime.
    # ponytail: Darwin-gated to keep this diff attributable to the macOS port, but nothing here is
    # Darwin-specific — the Linux build has the same gap. Drop the if(APPLE) to fix both.
    add_custom_command(TARGET Ship2Ship POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_SOURCE_DIR}/gamecontrollerdb.txt $<TARGET_FILE_DIR:Ship2Ship>/gamecontrollerdb.txt
    )
endif()

# Install — flat layout for the Windows ZIP and the Linux AppImage. NOT on Apple: the macOS block
# in the top-level CMakeLists installs the exe to Contents/MacOS, and this rule would additionally
# drop a duplicate copy into Contents/Resources (CPack's Bundle install prefix).
if(NOT APPLE)
    install(TARGETS Ship2Ship DESTINATION . COMPONENT combo)
    install(FILES "${SHIP2SHIP_CA_BUNDLE}" DESTINATION . COMPONENT combo)
    # The Archipelago world's oracle (`comborando --oracle`) runs from the install folder. OPTIONAL: it is built on
    # request (EXCLUDE_FROM_ALL), and a package made without it is the game as before.
    install(TARGETS comborando DESTINATION . COMPONENT combo OPTIONAL)
endif()
