// combo/net/ComboApHints.h
// Ship2Ship + Archipelago: the server's hints for the connected slot, with no socket, no game and no ImGui.
// Header-only and pure, so the client, comboui and the unit tests share it.
//
//   Hint        one hint as the server stores it (NetUtils.Hint), with its ids resolved to the names to show.
//   ParseHints  the value of the data storage key _read_hints_<team>_<slot>, a list of such hints, ids resolved through
//               a NameSource; an entry that does not parse costs only itself.
//   HintBook    the slot's known hints, thread-safe: the client replaces them with each list the server sends and
//               learns which are new; the hint tracker reads them.
//   HintToast / HintSentence   what a new hint says in the game and in the tracker.
//
// The server sends only hints that involve the slot, as the receiver of the item or as the finder of it.
#pragma once

#include <algorithm>
#include <cstdint>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "ComboApConsole.h"
#include "rando/ComboApSeed.h"

namespace ComboApHints {

// The data storage key of a slot's hints (Archipelago's MultiServer.on_changed_hints).
inline std::string StorageKey(int team, int slot) {
    return "_read_hints_" + std::to_string(team) + "_" + std::to_string(slot);
}

// Hint statuses (NetUtils.HintStatus) are ComboApConsole::kHint*.
struct Hint {
    int receiver = 0; // the slot that gets the item
    int finder = 0;   // the slot whose location holds it
    int64_t item = 0;
    int64_t location = 0;
    bool found = false;
    unsigned itemFlags = 0;
    unsigned status = ComboApConsole::kHintUnspecified;
    std::string entrance; // the entrance to take to the location, "" when none is told

    // Resolved for display; SafeText only (a game's own text system needs ComboRando::SafeApText on top).
    std::string receiverName;
    std::string finderName;
    std::string itemName;
    std::string locationName;
    bool receiverIsSelf = false;
    bool finderIsSelf = false;

    // The same hint after the server updates it (found, status): receiver, finder, item, location and entrance.
    std::string Key() const {
        return std::to_string(receiver) + "|" + std::to_string(finder) + "|" + std::to_string(location) + "|" +
               std::to_string(item) + "|" + entrance;
    }
};

// ---- parsing ----

inline bool ReadInt(const nlohmann::json& object, const char* key, int64_t& out) {
    const auto it = object.find(key);
    if (it == object.end() || !it->is_number_integer()) {
        return false;
    }
    out = it->get<int64_t>();
    return true;
}

inline std::string NameOr(const std::optional<std::string>& name, const std::string& fallback) {
    return ComboApConsole::SafeText(name ? *name : fallback);
}

// One element of the list. False when it is not a hint (no ids, wrong types).
inline bool ParseHint(const nlohmann::json& entry, const ComboApConsole::NameSource& names, Hint& out) {
    if (!entry.is_object()) {
        return false;
    }
    int64_t receiver = 0, finder = 0, item = 0, location = 0;
    if (!ReadInt(entry, "receiving_player", receiver) || !ReadInt(entry, "finding_player", finder) ||
        !ReadInt(entry, "item", item) || !ReadInt(entry, "location", location)) {
        return false;
    }
    Hint hint;
    hint.receiver = static_cast<int>(receiver);
    hint.finder = static_cast<int>(finder);
    hint.item = item;
    hint.location = location;
    const auto found = entry.find("found");
    hint.found = found != entry.end() && found->is_boolean() && found->get<bool>();
    int64_t number = 0;
    if (ReadInt(entry, "item_flags", number)) {
        hint.itemFlags = static_cast<unsigned>(number);
    }
    if (ReadInt(entry, "status", number)) {
        hint.status = static_cast<unsigned>(number);
    }
    // The server marks a found hint's status as found; either one says so.
    hint.found = hint.found || hint.status == ComboApConsole::kHintFound;
    const auto entrance = entry.find("entrance");
    if (entrance != entry.end() && entrance->is_string()) {
        hint.entrance = ComboApConsole::SafeText(entrance->get<std::string>());
    }
    hint.receiverName = NameOr(names.PlayerName(hint.receiver), "Player " + std::to_string(hint.receiver));
    hint.finderName = NameOr(names.PlayerName(hint.finder), "Player " + std::to_string(hint.finder));
    hint.itemName = NameOr(names.ItemName(item, hint.receiver), "Unknown item (ID:" + std::to_string(item) + ")");
    hint.locationName =
        NameOr(names.LocationName(location, hint.finder), "Unknown location (ID:" + std::to_string(location) + ")");
    hint.receiverIsSelf = names.ConcernsSelf(hint.receiver);
    hint.finderIsSelf = names.ConcernsSelf(hint.finder);
    out = std::move(hint);
    return true;
}

// The hints of a stored list that involve this slot, in the server's order.
inline std::vector<Hint> ParseHints(const nlohmann::json& value, const ComboApConsole::NameSource& names) {
    std::vector<Hint> hints;
    if (!value.is_array()) {
        return hints;
    }
    for (const nlohmann::json& entry : value) {
        Hint hint;
        if (ParseHint(entry, names, hint) && (hint.receiverIsSelf || hint.finderIsSelf)) {
            hints.push_back(std::move(hint));
        }
    }
    return hints;
}

// ---- wording ----

// "<Your|Player's> <item> is at <location>[ in <Player>'s world][ (entrance: <entrance>)]", as the places that show a
// hint split it.
struct Sentence {
    std::string subject; // "Your Hookshot", "Zelda's Bow"
    std::string place;   // "Kakariko Well Chest in Zelda's world"
};

// Names as the games' text systems take them: the game tag the apworld adds goes, and so does anything they cannot
// draw.
inline std::string ShownName(const std::string& name, const char* fallback) {
    return ComboRando::SafeApText(ComboRando::StripApGameTag(name), fallback);
}

inline Sentence MakeSentence(const Hint& hint) {
    const std::string item = ShownName(hint.itemName, ComboRando::kApUnknownItem);
    const std::string location = ShownName(hint.locationName, "a location");
    Sentence sentence;
    sentence.subject = hint.receiverIsSelf
                           ? "Your " + item
                           : ComboRando::SafeApText(hint.receiverName, ComboRando::kApUnknownPlayer) + "'s " + item;
    sentence.place = location;
    if (!hint.finderIsSelf) {
        sentence.place += " in " + ComboRando::SafeApText(hint.finderName, ComboRando::kApUnknownPlayer) + "'s world";
    }
    if (!hint.entrance.empty()) {
        sentence.place += " (entrance: " + ComboRando::SafeApText(hint.entrance, "") + ")";
    }
    return sentence;
}

// The line the tracker shows.
inline std::string HintText(const Hint& hint) {
    const Sentence sentence = MakeSentence(hint);
    return sentence.subject + " is at " + sentence.place;
}

// The notification a new hint raises: "Hint:" + "Your Hookshot is at" + "Kakariko Well Chest in Zelda's world".
inline ComboRando::ApToastText HintToast(const Hint& hint) {
    const Sentence sentence = MakeSentence(hint);
    return { "Hint:", sentence.subject + " is at", sentence.place };
}

// A burst of new hints shows the first few and one line for the rest.
inline constexpr size_t kMaxHintToastsPerBatch = 3;

inline std::vector<ComboRando::ApToastText> PlanHintToasts(const std::vector<Hint>& fresh) {
    std::vector<ComboRando::ApToastText> toasts;
    for (const Hint& hint : fresh) {
        if (toasts.size() == kMaxHintToastsPerBatch) {
            break;
        }
        toasts.push_back(HintToast(hint));
    }
    if (fresh.size() > kMaxHintToastsPerBatch) {
        toasts.push_back({ "Hint:", std::to_string(fresh.size() - kMaxHintToastsPerBatch) + " more new hints", "" });
    }
    return toasts;
}

// ---- order ----

// Open hints before found ones; among them, by the status the owner of the hint gave it (priority first), then by item
// and location so the list does not shuffle when the server sends it again.
inline int StatusRank(unsigned status) {
    switch (status) {
        case ComboApConsole::kHintPriority:
            return 0;
        case ComboApConsole::kHintUnspecified:
            return 1;
        case ComboApConsole::kHintNoPriority:
            return 2;
        case ComboApConsole::kHintAvoid:
            return 3;
        default:
            break;
    }
    return 4;
}

inline void SortForDisplay(std::vector<Hint>& hints) {
    std::stable_sort(hints.begin(), hints.end(), [](const Hint& a, const Hint& b) {
        if (a.found != b.found) {
            return !a.found;
        }
        if (StatusRank(a.status) != StatusRank(b.status)) {
            return StatusRank(a.status) < StatusRank(b.status);
        }
        return std::tie(a.itemName, a.locationName, a.finderName) < std::tie(b.itemName, b.locationName, b.finderName);
    });
}

// ---- the book ----

class HintBook {
  public:
    // A connection began (or began again): the next list is what the slot already knew, not news.
    void BeginConnection() {
        std::lock_guard<std::mutex> lock(mutex_);
        baselined_ = false;
    }

    // A different slot or room: nothing known.
    void Clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        hints_.clear();
        baselined_ = false;
        ++revision_;
    }

    // The server's whole list now. Returns the hints that were not in the list before and are still open, in the order
    // the server sent them; none for the first list of a connection.
    std::vector<Hint> Replace(std::vector<Hint> hints) {
        std::lock_guard<std::mutex> lock(mutex_);
        std::set<std::string> known;
        for (const Hint& hint : hints_) {
            known.insert(hint.Key());
        }
        std::vector<Hint> fresh;
        if (baselined_) {
            for (const Hint& hint : hints) {
                if (!hint.found && known.count(hint.Key()) == 0) {
                    fresh.push_back(hint);
                }
            }
        }
        hints_ = std::move(hints);
        baselined_ = true;
        ++revision_;
        return fresh;
    }

    std::vector<Hint> Snapshot() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<Hint> copy = hints_;
        SortForDisplay(copy);
        return copy;
    }

    // Changes whenever the list was replaced or cleared.
    uint64_t Revision() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return revision_;
    }

  private:
    mutable std::mutex mutex_;
    std::vector<Hint> hints_;
    bool baselined_ = false;
    uint64_t revision_ = 0;
};

} // namespace ComboApHints
