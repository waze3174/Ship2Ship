// combo/net/ComboArchipelago.h
// Ship2Ship + Archipelago: the online client. One connection for the whole launcher, next to Anchor's, on its own
// thread; the game side is reached only through GameLayer, which the launcher implements over the two games and the
// tests (combo/tests/ComboApClientHarness.cpp) over a fake. Only combo/net/ComboArchipelago.cpp includes the network
// libraries.
//
// What it does for the loaded file, in Tick (the game thread):
//   - sends every obtained check the server does not hold yet (ComboApSync::SendLedger);
//   - grants the items the server sends, in the server's order, from the file's saved receivedIndex, the start
//   inventory
//     among them (ComboApSync::ReceiveLedger), and writes the index with the grant (GameLayer::GrantBatch);
//   - catches the file up with the slot: every check the server holds that the file has not obtained (another save of
//     the slot opened it) is marked obtained, and the item the seed placed there is given when it is ours
//     (ComboApSync::CatchUpLedger, GameLayer::CatchUp);
//   - reports the goal once per connection;
//   - keeps the slot's hints (the server's data storage key _read_hints_<team>_<slot>, read on connect and watched with
//     SetNotify) and shows a notification for each new one that is still open.
// It syncs only the file whose slot and room it was connected for, and only while the games can take the work.
#pragma once

#include <cstdint>
#include <memory>
#include <ostream>
#include <string>
#include <vector>

#include "ComboApConsole.h"
#include "ComboApHints.h"
#include "ComboApSync.h"

namespace ComboArchipelago {

// Where to connect and as whom. The password is kept in memory and never written anywhere.
struct Target {
    std::string server;   // "host", "host:port", "ws://host:port" or "wss://host:port"
    std::string slotName; // the slot to connect as
    std::string password;
    std::string seedName; // the room the file was generated for: any other room is refused; "" accepts any
};

// The loaded file's Archipelago record (combo.archipelago in its save), or !valid when no such file is loaded.
struct SaveRecord {
    bool valid = false;
    int fileKey = -1; // which file: loading another one starts the receive count over
    std::string slotName;
    std::string seedName;
    int receivedIndex = 0;
};

struct Grant {
    ComboRando::GameId game = ComboRando::GAME_OOT;
    std::string nativeName;
};

enum class LogLevel { kInfo, kWarn, kError };

// Everything the client needs from the game. Called on the game thread, from Tick only.
class GameLayer {
  public:
    virtual ~GameLayer() = default;

    // The loaded file's record.
    virtual SaveRecord LoadedRecord() = 0;

    // True when the played game is in play, with the file's save of the other game resident too: checks can be read
    // and items given.
    virtual bool Ready() = 0;

    // Every obtained check of both games under its Archipelago location name.
    virtual std::vector<std::string> ObtainedLocations() = 0;

    // True once the file's goal is reached (both final bosses, or the Triforce Piece count).
    virtual bool GoalReached() = 0;

    // Marks these checks (Archipelago location names, "<check> (OoT)" or "<check> (MM)") obtained in the file, for
    // whichever game owns each, and gives the item the seed placed at each one that holds an item of this slot, the
    // way opening the check would; an item of another player is only marked. A check the file already obtained, or
    // does not shuffle, is left alone, so asking twice gives nothing twice. `done` is false when a game could not take
    // its part yet; the same list is then offered again.
    virtual ComboApSync::CatchUpResult CatchUp(const std::vector<std::string>& locations) = 0;

    // Gives the items and saves `newReceivedIndex` in the same save write. Returns false when it could not; nothing is
    // then counted as given and the same items come again.
    virtual bool GrantBatch(const std::vector<Grant>& grants, int newReceivedIndex) = 0;

    virtual void Toast(const ComboApSync::ToastText& toast) = 0;
    virtual void Log(LogLevel level, const std::string& line) = 0;

    // The console's /connect and /disconnect: the game side saves the connection with the file and calls
    // Client::Connect or Disconnect, as the menu's buttons do. `address` is empty to use the one saved with the file.
    // Returns why it could not connect, or "".
    virtual std::string ConsoleConnect(const std::string& address, const std::string& password) = 0;
    virtual void ConsoleDisconnect() = 0;
};

enum class Phase {
    kOff,        // no connection wanted
    kConnecting, // connecting, or waiting to retry
    kConnected,  // in the room as the slot
    kRefused,    // the server refused the slot (name, password or version); not retried
    kWrongRoom,  // the server's room is not the one the file was generated for; not retried
};

struct Status {
    Phase phase = Phase::kOff;
    std::string text;       // one line for the menu
    int receivedIndex = 0;  // items given from the server's list
    int itemsWaiting = 0;   // received and not given yet
    int checksKnown = 0;    // checks the server holds for the slot, sent or not
    int checksUnmapped = 0; // obtained checks that are not Archipelago locations (pre-placed items)
};

struct Config {
    std::string cacheDirectory; // the data packages of the rooms visited are kept here
    std::string certStorePath;  // a CA bundle trusted for wss:// in addition to the system's roots (ComboApTls.h)
};

class Client {
  public:
    Client(GameLayer& game, Config config);
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    // Starts, or restarts, the connection. Thread-safe.
    void Connect(const Target& target);
    // Closes it. Thread-safe.
    void Disconnect();

    // Once per game frame, on the game thread: cheap between its own intervals.
    void Tick();

    // The console's scrollback: what the server prints and what the client says. Thread-safe.
    ComboApConsole::Log& Console();

    // The slot's hints as the server last listed them, for the hint tracker. Thread-safe.
    ComboApHints::HintBook& Hints();

    // A line the player typed into the console ("!hint Bow", chat, or a "/" command). Thread-safe; it is run by the
    // next Tick, on the game thread.
    void SubmitInput(const std::string& text);

    Status GetStatus() const;
    Target GetTarget() const;

    // True when wss:// is built in.
    static bool TlsAvailable();

    struct Impl; // opaque: the worker half in ComboArchipelago.cpp reaches it

  private:
    std::unique_ptr<Impl> impl_;
};

// One TLS handshake with `hostPort` ("archipelago.gg:443"), checking the certificate chain and the host name the way a
// wss:// connection does, with the same roots (the system's and `bundledRoots`). `verifyHost`, when not empty, is the
// name the certificate must be valid for instead of the host connected to (a deliberately wrong one makes the probe
// fail). Writes one line to `out` and returns the exit code the CI scripts read: 0 verified, 1 certificate refused, 2
// no answer (no network), 3 bad argument, 4 this build has no TLS.
int RunTlsProbe(const std::string& hostPort, const std::string& verifyHost, const std::string& bundledRoots,
                std::ostream& out);

} // namespace ComboArchipelago
