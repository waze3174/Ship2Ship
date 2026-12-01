// combo/rando/ComboApYamlExport.h
// ComboShip: the Randomizer tab's "Export to Archipelago YAML". It turns the menu's current randomizer settings into a
// player YAML of the Ship2Ship apworld (apworld/ship2ship), in the typed option format the 0.3.1 apworld reads.
// Header-only and std plus nlohmann only, so the menu (comboui), the headless generator and the tests share it.
//
// Nothing about the options is written here: every typed option (its CVar, its default, its values' names and numbers)
// comes from apworld/ship2ship/data/options_schema.json, the file the apworld builds its options from, and the
// cross-game options come from the same CVars and tables the in-game generator reads (SharedItems.h, ComboGames.h,
// ComboLostWoodsLink.h). Only what differs from the default is written, as `update_options_schema.py` named it:
//   toggle   true / false          choice   the value's name, in quotes          range   the number
// Names are quoted because YAML reads a bare yes, no, on or off (the names of many choices) as a boolean.
// A setting the schema lists as not typed has no Archipelago option (it is owned by the goal, unsupported, or a list)
// and is not exported; the result's notes say so for each one the player has set.
#pragma once

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "ComboGames.h"
#include "ComboLostWoodsLink.h"
#include "SharedItems.h"

namespace ComboRando::ApYaml {

inline constexpr const char* kGameName = "Ship2Ship";
inline constexpr const char* kMinArchipelagoVersion = "0.6.9";
inline constexpr size_t kSlotNameMaxChars = 16;
inline constexpr int kMaxTriforcePieces = 100; // the apworld's MAX_TRIFORCE_PIECES (kMaxComboTriforcePieces)

// The menu's CVars that are Ship2Ship's own and not in the schema (combo/gui/ComboMenu.cpp, OTRGlobals.cpp).
inline constexpr const char* kStartingGameCVar = "gCombo.Rando.StartingGame";
inline constexpr const char* kTriforceHuntCVar = "gCombo.Rando.TriforceHunt";
inline constexpr const char* kTriforceRequiredCVar = "gCombo.Rando.TriforceRequired";
inline constexpr const char* kTriforceTotalCVar = "gCombo.Rando.TriforceTotal";
inline constexpr const char* kUnifiedInventoryCVar = "gCombo.Rando.UnifiedInventory";
inline constexpr const char* kFormLogicCreditCVar = "gCombo.Rando.FormLogicCredit";
inline constexpr const char* kMmEntrancePrefix = "gCombo.Rando.Entrances.MM.";
inline constexpr const char* kCrossEntrancePrefix = "gCombo.Rando.Entrances.Cross.";
inline constexpr const char* kCrossPercentCVar = "gCombo.Rando.Entrances.Cross.Percent";
inline constexpr int kDefaultTriforcePieces = 15;
inline constexpr int kDefaultCrossPercent = 50;

// The apworld's option keys (apworld/ship2ship/options.py) and the names of its entrance keys, in the CVars' spelling.
inline constexpr const char* kMmEntranceKeys[] = { "overworld", "interior", "dungeon", "decoupled", "mixed" };
inline constexpr const char* kCrossEntranceKeys[] = { "overworld", "interior", "dungeon" };
// StartingGame's values: the CVar's number and the apworld's choice name.
inline constexpr const char* kStartingGameNames[] = { "ocarina_of_time", "majoras_mask", "random" };

// What the exporter reads of the settings, so the menu (the CVar store), the headless generator and the tests (a
// ship2ship.json) can each supply them.
// Majora's Mask's starting items as the game reads them (mm/2s2h/Rando/StartingItems.cpp): a list of item spoiler names
// in the config, outside the CVars. `set` is false when the config has none (the game then starts with its own kit, so
// the file says nothing); an emptied list is set with no names.
struct StartingItemsList {
    bool set = false;
    std::vector<std::string> names;
};

struct Settings {
    // Whether the player has set the setting to something: a number other than 0, text, or a list (an emptied list
    // counts, because it replaces the game's default one).
    std::function<bool(const std::string& cvar)> isSet;
    std::function<int(const std::string& cvar, int fallback)> integer;
    // The tags (apworld oot_tricks keys) of the OoT tricks the player enabled. The CVar may hold the older numbered
    // spelling too; whoever knows the game's own table resolves it.
    std::function<std::vector<std::string>()> enabledTrickTags;
    std::function<StartingItemsList()> startingItems;
};

struct Export {
    std::string yaml;
    std::vector<std::string> notes; // what could not be exported, one line each
    int typedOptions = 0;           // typed oot_ and mm_ options written
};

// ---- the slot name ----

inline std::string TrimmedSlotName(const std::string& typed) {
    constexpr const char* kWhitespace = " \t\r\n";
    const size_t first = typed.find_first_not_of(kWhitespace);
    if (first == std::string::npos) {
        return "";
    }
    return typed.substr(first, typed.find_last_not_of(kWhitespace) - first + 1);
}

inline size_t CharacterCount(const std::string& utf8) {
    return static_cast<size_t>(
        std::count_if(utf8.begin(), utf8.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }));
}

// Why `typed` cannot be an Archipelago slot name, or "". Archipelago (Generate.py handle_name) cuts a name to 16
// characters, reads %number%, %player% and {number} as templates, and refuses "Archipelago".
inline std::string SlotNameProblem(const std::string& typed) {
    const std::string name = TrimmedSlotName(typed);
    if (name.empty()) {
        return "Enter the slot name.";
    }
    if (CharacterCount(name) > kSlotNameMaxChars) {
        return "A slot name has at most " + std::to_string(kSlotNameMaxChars) + " characters (this one has " +
               std::to_string(CharacterCount(name)) + ").";
    }
    for (const char c : name) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u < 0x20 || u == 0x7F) {
            return "A slot name cannot hold control characters.";
        }
        if (c == '{' || c == '}' || c == '%') {
            return "A slot name cannot hold { } or %, which Archipelago reads as name templates.";
        }
    }
    if (name == "Archipelago") {
        return "Archipelago is reserved: pick another slot name.";
    }
    return "";
}

// "Ship2Ship-<name>.yaml", the name cut down to letters, digits, space, dot, dash and underscore.
inline std::string FileNameFor(const std::string& slotName) {
    std::string safe;
    for (const char c : TrimmedSlotName(slotName)) {
        const bool plain = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == ' ' ||
                           c == '.' || c == '-' || c == '_';
        safe.push_back(plain ? c : '_');
    }
    while (!safe.empty() && (safe.back() == ' ' || safe.back() == '.')) {
        safe.pop_back();
    }
    return std::string(kGameName) + "-" + (safe.empty() ? "Player" : safe) + ".yaml";
}

// ---- YAML text ----

inline std::string Quoted(const std::string& text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            out.push_back('\\');
        }
        out.push_back(c);
    }
    return out + "\"";
}

inline std::string Bool(bool value) {
    return value ? "true" : "false";
}

// ---- the typed options ----

namespace Detail {

// A game's typed option as a YAML value when the CVar's value differs from the default, or "" when it does not. A
// value the schema has no place for is not written and adds a note.
inline std::string TypedValue(const nlohmann::json& option, const Settings& settings, std::vector<std::string>& notes) {
    const std::string cvar = option.at("cvar").get<std::string>();
    const std::string kind = option.at("kind").get<std::string>();
    const int defaultValue = option.at("default").get<int>();
    const int first = kind == "range" ? option.at("range").at("first").get<int>() : 0;
    const int step = kind == "range" ? option.at("range").at("step").get<int>() : 1;
    const int cvarFirst = kind == "range" ? option.at("range").at("cvarFirst").get<int>() : 0;
    const int cvarDefault = cvarFirst + (defaultValue - first) / step;
    const int raw = settings.integer(cvar, cvarDefault);
    if (raw == cvarDefault) {
        return "";
    }
    const std::string label = option.at("key").get<std::string>();
    if (kind == "toggle") {
        if (raw != 0 && raw != 1) {
            notes.push_back(label + ": " + std::to_string(raw) + " is not off or on; left out");
            return "";
        }
        return Bool(raw == 1);
    }
    if (kind == "choice") {
        for (const auto& choice : option.at("choices")) {
            if (choice.at("value").get<int>() == raw) {
                return Quoted(choice.at("name").get<std::string>());
            }
        }
        notes.push_back(label + ": " + std::to_string(raw) + " is not one of its values; left out");
        return "";
    }
    const int number = first + (raw - cvarFirst) * step;
    const int last = option.at("range").at("last").get<int>();
    if (number < first || number > last) {
        notes.push_back(label + ": " + std::to_string(number) + " is outside " + std::to_string(first) + " to " +
                        std::to_string(last) + "; left out");
        return "";
    }
    return std::to_string(number);
}

// The schema's typed options of one game that differ from their defaults, as "key: value" lines (without indent).
inline std::vector<std::string> TypedLines(const nlohmann::json& game, const Settings& settings,
                                           std::vector<std::string>& notes) {
    std::vector<std::string> lines;
    for (const auto& option : game.at("options")) {
        const std::string value = TypedValue(option, settings, notes);
        if (!value.empty()) {
            lines.push_back(option.at("key").get<std::string>() + ": " + value);
        }
    }
    return lines;
}

// `mm_starting_items` from the config's list: {item: count} in the menu's order, or {} for an emptied list; nothing
// when the config has no list or the list is the game's own kit. A name the menu does not offer, or more of an item
// than it lets a player add, is left out with a note.
inline std::vector<std::string> StartingItemsLines(const nlohmann::json& game, const Settings& settings,
                                                   std::vector<std::string>& notes) {
    const StartingItemsList list = settings.startingItems();
    if (!list.set) {
        return {};
    }
    const nlohmann::json& schema = game.at("startingItems");
    std::map<std::string, int> counts;
    for (const std::string& name : list.names) {
        ++counts[name];
    }
    std::map<std::string, int> kept;
    std::vector<std::string> lines;
    for (const auto& item : schema.at("items")) {
        const std::string key = item.at("key").get<std::string>();
        const auto asked = counts.find(key);
        if (asked == counts.end()) {
            continue;
        }
        const int most = item.at("max").get<int>();
        if (asked->second > most) {
            notes.push_back("mm_starting_items: " + key + " is listed " + std::to_string(asked->second) +
                            " times and the game's menu allows " + std::to_string(most) +
                            "; the extra copies are left out");
        }
        kept[key] = std::min(asked->second, most);
        lines.push_back("  " + Quoted(key) + ": " + std::to_string(kept[key]));
        counts.erase(asked);
    }
    for (const auto& [name, count] : counts) {
        notes.push_back("mm_starting_items: " + name + " is not an item the game's menu offers; left out");
    }
    std::map<std::string, int> kit;
    for (const auto& [name, count] : schema.at("default").items()) {
        kit[name] = count.get<int>();
    }
    if (kept == kit) {
        return {};
    }
    if (lines.empty()) {
        return { "mm_starting_items: {}" };
    }
    lines.insert(lines.begin(), "mm_starting_items:");
    return lines;
}

inline void NoteSkippedSettings(const nlohmann::json& game, const Settings& settings, std::vector<std::string>& notes) {
    for (const auto& entry : game.at("notTyped")) {
        const std::string setting = entry.at("setting").get<std::string>();
        if (settings.isSet(setting)) {
            notes.push_back(setting + ": " + entry.at("reason").get<std::string>());
        }
    }
}

// The families the menu shares, by the apworld's key: each family's CVar, the six warp songs sharing one.
inline std::vector<std::string> SharedItemKeys(const Settings& settings) {
    std::vector<std::string> keys;
    for (int i = 0; i < SF_COUNT; ++i) {
        const SharedFamilyDef& family = SharedFamilyTable()[i];
        if (settings.integer(family.cvar, 0) != 0) {
            keys.push_back(family.key);
        }
    }
    std::sort(keys.begin(), keys.end());
    return keys;
}

// The entrance keys whose CVar (the prefix, then the key with a capital) is on.
template <size_t N>
std::vector<std::string> EntranceKeys(const std::string& prefix, const char* const (&keys)[N],
                                      const Settings& settings) {
    std::vector<std::string> chosen;
    for (const char* key : keys) {
        std::string suffix = key;
        suffix[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(suffix[0])));
        if (settings.integer(prefix + suffix, 0) != 0) {
            chosen.push_back(key);
        }
    }
    return chosen;
}

inline void AppendList(std::vector<std::string>& lines, const std::string& key,
                       const std::vector<std::string>& values) {
    if (values.empty()) {
        lines.push_back(key + ": []");
        return;
    }
    lines.push_back(key + ":");
    for (const std::string& value : values) {
        lines.push_back("- " + Quoted(value));
    }
}

// The options that are Ship2Ship's own (apworld/ship2ship/options.py): the goal, the starting game, what is shared, the
// cross-game switches and entrances, and the tricks.
inline std::vector<std::string> CrossGameLines(const Settings& settings, const std::set<std::string>& knownTricks,
                                               std::vector<std::string>& notes) {
    std::vector<std::string> lines;
    const bool hunt = settings.integer(kTriforceHuntCVar, 0) != 0;
    lines.push_back(std::string("goal: ") + (hunt ? "triforce_hunt" : "bosses"));
    if (hunt) {
        const int required =
            std::clamp(settings.integer(kTriforceRequiredCVar, kDefaultTriforcePieces), 1, kMaxTriforcePieces);
        const int total =
            std::clamp(settings.integer(kTriforceTotalCVar, kDefaultTriforcePieces), required, kMaxTriforcePieces);
        lines.push_back("triforce_pieces_required: " + std::to_string(required));
        lines.push_back("triforce_pieces_total: " + std::to_string(total));
    }
    const int games = settings.integer(kComboGamesCVar, COMBO_GAMES_BOTH);
    if (ComboGamesFromInt(games) != COMBO_GAMES_BOTH) {
        notes.push_back("Games is one game only in the menu; the Archipelago world always plays both games");
    }
    lines.push_back("games: both");
    const int startingGame = std::clamp(settings.integer(kStartingGameCVar, 0), 0, 2);
    lines.push_back(std::string("starting_game: ") + kStartingGameNames[startingGame]);
    AppendList(lines, "shared_items", SharedItemKeys(settings));
    lines.push_back("unified_inventory: " + Bool(settings.integer(kUnifiedInventoryCVar, 0) != 0));
    lines.push_back("form_logic_credit: " + Bool(settings.integer(kFormLogicCreditCVar, 0) != 0));
    lines.push_back("lost_woods_link: " + Bool(settings.integer(LostWoodsLink::kCVar, LostWoodsLink::kDefault) != 0));
    AppendList(lines, "mm_entrances", EntranceKeys(kMmEntrancePrefix, kMmEntranceKeys, settings));
    AppendList(lines, "cross_entrances", EntranceKeys(kCrossEntrancePrefix, kCrossEntranceKeys, settings));
    lines.push_back("cross_entrance_percent: " +
                    std::to_string(std::clamp(settings.integer(kCrossPercentCVar, kDefaultCrossPercent), 0, 100)));
    std::vector<std::string> tricks;
    for (const std::string& tag : settings.enabledTrickTags()) {
        if (knownTricks.count(tag) != 0) {
            tricks.push_back(tag);
        } else {
            notes.push_back("the trick '" + tag + "' is not one the Archipelago world knows; left out");
        }
    }
    if (!tricks.empty()) {
        std::sort(tricks.begin(), tricks.end());
        AppendList(lines, "oot_tricks", tricks);
    }
    return lines;
}

inline void AppendIndented(std::string& out, const std::vector<std::string>& lines, const char* indent) {
    for (const std::string& line : lines) {
        out += indent + line + "\n";
    }
}

} // namespace Detail

// The player YAML for `slotName` (already valid: SlotNameProblem is ""), from `schema` (options_schema.json) and the
// current settings. `shipVersion` is the Ship2Ship version, the least the apworld must be.
inline Export Build(const nlohmann::json& schema, const Settings& settings, const std::string& slotName,
                    const std::string& shipVersion) {
    Export result;
    std::set<std::string> knownTricks;
    for (const auto& trick : schema.at("oot").at("tricks")) {
        knownTricks.insert(trick.at("tag").get<std::string>());
    }
    std::vector<std::string> cross = Detail::CrossGameLines(settings, knownTricks, result.notes);
    std::vector<std::string> oot = Detail::TypedLines(schema.at("oot"), settings, result.notes);
    std::vector<std::string> mm = Detail::TypedLines(schema.at("mm"), settings, result.notes);
    const std::vector<std::string> startingItems = Detail::StartingItemsLines(schema.at("mm"), settings, result.notes);
    Detail::NoteSkippedSettings(schema.at("oot"), settings, result.notes);
    Detail::NoteSkippedSettings(schema.at("mm"), settings, result.notes);
    result.typedOptions = static_cast<int>(oot.size() + mm.size()) + (startingItems.empty() ? 0 : 1);

    std::string& out = result.yaml;
    out += "# Ship2Ship " + shipVersion + ": the Randomizer tab's current settings as an Archipelago player file.\n";
    out +=
        "# Only settings that differ from their default are listed. Open this file in Archipelago's Options Creator\n";
    out += "# or edit it by hand; the Ship2Ship apworld must be in Archipelago's custom_worlds folder.\n";
    for (const std::string& note : result.notes) {
        out += "# Not exported: " + note + "\n";
    }
    out += "\nname: " + Quoted(TrimmedSlotName(slotName)) + "\n";
    out += std::string("description: ") + kGameName + " from the Randomizer tab's settings\n";
    out += std::string("game: ") + kGameName + "\n";
    out += std::string("requires:\n  version: ") + kMinArchipelagoVersion + "\n  game:\n    " + kGameName + ": " +
           shipVersion + "\n";
    out += std::string(kGameName) + ":\n";
    Detail::AppendIndented(out, cross, "  ");
    Detail::AppendIndented(out, oot, "  ");
    Detail::AppendIndented(out, mm, "  ");
    Detail::AppendIndented(out, startingItems, "  ");
    return result;
}

// ---- settings from a ship2ship.json ----

// The CVars of a Ship2Ship config file ({"CVars": {"gCombo": {"Rando": {...}}}}), by their dotted names.
class ConfigSettings {
  public:
    explicit ConfigSettings(nlohmann::json config, std::function<std::vector<std::string>(const std::string&)> tags)
        : cvars_(config.value("CVars", nlohmann::json::object())), tagsOfCsv_(std::move(tags)) {
    }

    static bool Load(const std::string& path, nlohmann::json& into, std::string& error) {
        std::ifstream in(path);
        if (!in.is_open()) {
            error = "cannot open " + path;
            return false;
        }
        into = nlohmann::json::parse(in, nullptr, false);
        if (!into.is_object()) {
            error = path + " is not a JSON object";
            return false;
        }
        return true;
    }

    // The settings view of this file. The object must outlive it.
    Settings View() const {
        Settings view;
        view.isSet = [this](const std::string& cvar) {
            const nlohmann::json* value = Find(cvar);
            if (value == nullptr) {
                return false;
            }
            if (value->is_number() || value->is_boolean()) {
                return value->get<double>() != 0.0;
            }
            // A list the player emptied is stored as null: it replaces the game's default list, so it counts.
            if (value->is_string()) {
                return !value->get<std::string>().empty();
            }
            return value->is_null() || !value->empty();
        };
        view.integer = [this](const std::string& cvar, int fallback) {
            const nlohmann::json* value = Find(cvar);
            if (value == nullptr || !(value->is_number_integer() || value->is_boolean())) {
                return fallback;
            }
            return value->is_boolean() ? static_cast<int>(value->get<bool>()) : value->get<int>();
        };
        view.enabledTrickTags = [this]() {
            const nlohmann::json* csv = Find(kTricksCVar);
            return tagsOfCsv_(csv != nullptr && csv->is_string() ? csv->get<std::string>() : std::string());
        };
        view.startingItems = [this]() { return StartingItemsOf(Find(kStartingItemsCVar)); };
        return view;
    }

    static constexpr const char* kTricksCVar = "gRandoSettings.EnabledTricks";
    static constexpr const char* kStartingItemsCVar = "gRando.StartingItems";

    // The list as the game reads it: an array is the list, null an emptied one; no key (or text, which the game clears)
    // is none.
    static StartingItemsList StartingItemsOf(const nlohmann::json* value) {
        StartingItemsList list;
        if (value == nullptr || value->is_string()) {
            return list;
        }
        list.set = value->is_array() || value->is_null();
        if (value->is_array()) {
            for (const auto& name : *value) {
                if (name.is_string()) {
                    list.names.push_back(name.get<std::string>());
                }
            }
        }
        return list;
    }

  private:
    const nlohmann::json* Find(const std::string& cvar) const {
        const nlohmann::json* node = &cvars_;
        size_t start = 0;
        while (start <= cvar.size()) {
            const size_t dot = cvar.find('.', start);
            const std::string part = cvar.substr(start, dot == std::string::npos ? std::string::npos : dot - start);
            if (!node->is_object() || !node->contains(part)) {
                return nullptr;
            }
            node = &(*node)[part];
            if (dot == std::string::npos) {
                return node;
            }
            start = dot + 1;
        }
        return nullptr;
    }

    nlohmann::json cvars_;
    std::function<std::vector<std::string>(const std::string&)> tagsOfCsv_;
};

// The tags of a trick CSV when it already names tricks by their tags (what the menu writes).
inline std::vector<std::string> TagsOfPlainCsv(const std::string& csv) {
    std::vector<std::string> tags;
    std::stringstream stream(csv);
    for (std::string tag; std::getline(stream, tag, ',');) {
        if (!tag.empty()) {
            tags.push_back(tag);
        }
    }
    return tags;
}

} // namespace ComboRando::ApYaml
