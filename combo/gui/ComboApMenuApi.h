// combo/gui/ComboApMenuApi.h
//
// The plain-C table through which Settings > Online > Archipelago (comboui.dll) reaches the launcher's client. The
// launcher fills it and hands it over with ComboUI_SetArchipelagoApi; strings are fixed buffers so nothing crosses the
// module boundary as a C++ object.
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define COMBO_AP_TEXT_MAX 256

// The connection's phase, as ComboArchipelago::Phase numbers it (ComboShip.cpp checks they agree).
enum {
    COMBO_AP_PHASE_OFF = 0,
    COMBO_AP_PHASE_CONNECTING = 1,
    COMBO_AP_PHASE_CONNECTED = 2,
    COMBO_AP_PHASE_REFUSED = 3,
    COMBO_AP_PHASE_WRONG_ROOM = 4,
};

// What the panel shows.
typedef struct ComboApMenuState {
    int32_t fileLoaded;   // the loaded file is an Archipelago file
    int32_t tlsAvailable; // wss:// is built in
    int32_t phase;
    int32_t receivedIndex;
    int32_t itemsWaiting;
    int32_t checksKnown;
    int32_t checksUnmapped;
    char status[COMBO_AP_TEXT_MAX];   // one line
    char server[COMBO_AP_TEXT_MAX];   // the file's saved server
    char slot[COMBO_AP_TEXT_MAX];     // the slot name to connect as
    char fileSlot[COMBO_AP_TEXT_MAX]; // the slot the file was generated for
} ComboApMenuState;

// The console's scrollback, one line at a time (combo/net/ComboApConsole.h). `color` is 0xAARRGGBB, or 0 for the
// window's own text colour; the strings are valid only during the visit.
typedef struct ComboApConsoleSpan {
    uint32_t color;
    const char* text;
} ComboApConsoleSpan;

typedef struct ComboApConsoleLine {
    uint64_t sequence; // grows with every line added
    int32_t spanCount;
    const ComboApConsoleSpan* spans;
} ComboApConsoleLine;

typedef void (*ComboApConsoleVisitFn)(void* user, const ComboApConsoleLine* line);

// One of the slot's hints for the hint tracker (combo/net/ComboApHints.h). The strings are valid only during the visit.
typedef struct ComboApHintRow {
    int32_t found;          // the item was found
    uint32_t status;        // the hint's status: 0 unspecified, 10 no priority, 20 avoid, 30 priority, 40 found
    int32_t receiverIsSelf; // the item is ours
    int32_t finderIsSelf;   // the item is at one of our locations
    const char* subject;    // "Your Hookshot", "Zelda's Bow"
    const char* place;      // "Kakariko Well Chest in Zelda's world"
} ComboApHintRow;

typedef void (*ComboApHintVisitFn)(void* user, const ComboApHintRow* row);

typedef struct ComboApMenuApi {
    void (*getState)(ComboApMenuState* out);
    // Saves the server and slot in the loaded file and connects. The password is used for this connection only.
    void (*connect)(const char* server, const char* slot, const char* password);
    // Disconnects and stops reconnecting when the file loads next time.
    void (*disconnect)(void);

    // Changes whenever the console gained lines or was cleared.
    uint64_t (*consoleRevision)(void);
    // Calls `visit` for every line numbered after `afterSequence` (0 for all), oldest first, with the launcher's
    // console locked: copy what you need. Returns 1 when lines already numbered `afterSequence` or less were cleared:
    // drop them.
    int32_t (*consoleVisit)(uint64_t afterSequence, ComboApConsoleVisitFn visit, void* user);
    // A line the player typed: "!..." and chat go to the server, "/..." is a client command.
    void (*consoleSubmit)(const char* text);
    void (*consoleClear)(void);

    // Changes whenever the slot's hints were replaced or cleared.
    uint64_t (*hintsRevision)(void);
    // Calls `visit` for each known hint, open ones first.
    void (*hintsVisit)(ComboApHintVisitFn visit, void* user);
} ComboApMenuApi;

#ifdef __cplusplus
}
#endif
