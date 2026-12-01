#include "OptionSchema.h"

#include <nlohmann/json.hpp>
#include <unordered_map>

#include "StaticData.h"

extern "C" {
#include "overlays/actors/ovl_En_Sth/z_en_sth.h"
}

// The value names the rando menu shows (Menu.cpp), so the schema and the menu cannot disagree.
extern std::unordered_map<int32_t, const char*> logicOptions;
extern std::unordered_map<int32_t, const char*> accessDungeonOptions;
extern std::unordered_map<int32_t, const char*> accessTrialsOptions;
extern std::unordered_map<int32_t, const char*> dungeonItemPlacementOptions;
extern std::unordered_map<int32_t, const char*> remainsShuffleOptions;
extern std::unordered_map<int32_t, const char*> songShuffleOptions;

namespace Rando {

namespace StaticData {

namespace {

constexpr const char* kSectionLogic = "Logic and Access";
constexpr const char* kSectionChecks = "Shuffled Checks";
constexpr const char* kSectionScenery = "Scenery Drops";
constexpr const char* kSectionItemPool = "Item Pool";
constexpr const char* kSectionDungeonItems = "Dungeon Items";
constexpr const char* kSectionTime = "Shuffle Time";
constexpr const char* kSectionStarting = "Starting Items";
constexpr const char* kSectionHints = "Hints";
constexpr const char* kSectionGoal = "Goal";

constexpr int32_t kMaxRemains = 4;
constexpr int32_t kMaxMasks = 20;
constexpr int32_t kMaxTraps = 100;
constexpr int32_t kMaxStartingHearts = 20;
constexpr int32_t kMaxHintStrength = 100;
constexpr int32_t kLastClockMinute = 359; // Final Hours start time, 00:00 to 05:59
constexpr int32_t kMaxTriforcePieces = 1000;

std::map<int32_t, const char*> Sorted(const std::unordered_map<int32_t, const char*>& labels) {
    return { labels.begin(), labels.end() };
}

RandoOptionMeta Toggle(const char* name, const char* section, const char* description) {
    return { name, section, OptionKind::Toggle, description, {}, 0, 1, false };
}

RandoOptionMeta Choice(const char* name, const char* section, const char* description,
                       std::map<int32_t, const char*> labels) {
    return { name, section, OptionKind::Choice, description, std::move(labels), 0, 0, false };
}

RandoOptionMeta Range(const char* name, const char* section, const char* description, int32_t min, int32_t max) {
    return { name, section, OptionKind::Range, description, {}, min, max, false };
}

RandoOptionMeta ComboOwned(RandoOptionMeta meta) {
    meta.comboOwned = true;
    return meta;
}

std::map<RandoOptionId, RandoOptionMeta> BuildMetaTable() {
    const std::map<int32_t, const char*> clockModes = { { RO_CLOCK_SHUFFLE_RANDOM, "Random" },
                                                        { RO_CLOCK_SHUFFLE_ASCENDING, "Progressive: Ascending" },
                                                        { RO_CLOCK_SHUFFLE_DESCENDING, "Progressive: Descending" } };
    // clang-format off
    std::map<RandoOptionId, RandoOptionMeta> table = {
        { RO_LOGIC, Choice("Logic", kSectionLogic, "How the items are shuffled. Glitchless guarantees the seed is beatable without glitches.", Sorted(logicOptions)) },
        { RO_ACCESS_DUNGEONS, Choice("Dungeon Access", kSectionLogic, "What opens each temple: its transformation, its song, either, both or nothing.", Sorted(accessDungeonOptions)) },
        { RO_ACCESS_TRIALS, Choice("Trials Access", kSectionLogic, "What opens each moon trial.", Sorted(accessTrialsOptions)) },
        { RO_ACCESS_MAJORA_REMAINS_COUNT, Range("Majora Access Remains Required", kSectionLogic, "Boss remains needed to reach Majora.", 0, kMaxRemains) },
        { RO_ACCESS_MAJORA_MASKS_COUNT, Range("Majora Access Masks Required", kSectionLogic, "Masks needed to reach Majora.", 0, kMaxMasks) },
        { RO_ACCESS_MOON_REMAINS_COUNT, Range("Moon Access Remains Required", kSectionLogic, "Boss remains needed to enter the Moon.", 0, kMaxRemains) },
        { RO_ACCESS_MOON_MASKS_COUNT, Range("Moon Access Masks Required", kSectionLogic, "Masks needed to enter the Moon.", 0, kMaxMasks) },

        { RO_SHUFFLE_SONGS, Choice("Shuffle Songs", kSectionChecks, "Where the songs taught in the world may be found.", Sorted(songShuffleOptions)) },
        { RO_SHUFFLE_BOSS_REMAINS, Choice("Shuffle Boss Remains", kSectionChecks, "Where each temple boss's remains may be found.", Sorted(remainsShuffleOptions)) },
        { RO_SHUFFLE_OWL_STATUES, Toggle("Shuffle Owl Statues", kSectionChecks, "Activating an owl statue is a check.") },
        { RO_SHUFFLE_SHOPS, Toggle("Shuffle Shops", kSectionChecks, "Items sold in shops are checks, with randomized prices.") },
        { RO_SHUFFLE_TINGLE_SHOPS, Toggle("Shuffle Tingle Maps", kSectionChecks, "Maps sold by Tingle are checks, with randomized prices.") },
        { RO_SHUFFLE_COWS, Toggle("Shuffle Cows", kSectionChecks, "Playing Epona's Song to a cow is a check.") },
        { RO_SHUFFLE_ENEMY_DROPS, Toggle("Shuffle Enemy Drops", kSectionChecks, "The first drop from each non-boss enemy is a check.") },
        { RO_SHUFFLE_FROGS, Toggle("Shuffle Frogs", kSectionChecks, "Talking to each of the four scattered choir frogs while wearing Don Gero's Mask is a check.") },
        { RO_SHUFFLE_BUTTERFLIES, Toggle("Shuffle Butterflies", kSectionChecks, "Butterfly swarms in the overworld are checks.") },
        { RO_SHUFFLE_FREESTANDING_ITEMS, Toggle("Shuffle Freestanding Items", kSectionChecks, "Items sitting out in the world (hearts, rupees, arrows, etc.) are checks.") },
        { RO_SHUFFLE_WONDER_ITEMS, Toggle("Shuffle Wonder Items", kSectionChecks, "Invisible touch and shoot triggers scattered around the world are checks.") },
        { RO_SHUFFLE_GOLD_SKULLTULAS, Toggle("Shuffle Gold Skulltulas", kSectionChecks, "Gold Skulltulas in the two Spider Houses are checks.") },
        { RO_SKULLTULA_TOKENS_REQUIRED, Range("Required Gold Skulltula Tokens", kSectionChecks, "Gold Skulltula tokens needed to obtain the Spider House checks.", 1, SPIDER_HOUSE_TOKENS_REQUIRED) },
        { RO_SKULLTULA_SHUFFLED, Range("Shuffled Gold Skulltulas", kSectionChecks, "How many Gold Skulltulas in each Spider House are randomized checks. The rest contain their own token.", 1, SPIDER_HOUSE_TOKENS_REQUIRED) },

        { RO_SHUFFLE_POT_DROPS, Toggle("Shuffle Pot Drops", kSectionScenery, "Breaking each pot is a check.") },
        { RO_SHUFFLE_CRATE_DROPS, Toggle("Shuffle Crate Drops", kSectionScenery, "Breaking each crate is a check.") },
        { RO_SHUFFLE_BARREL_DROPS, Toggle("Shuffle Barrel Drops", kSectionScenery, "Breaking each barrel is a check.") },
        { RO_SHUFFLE_SNOWBALL_DROPS, Toggle("Shuffle Snowball Drops", kSectionScenery, "Breaking each large snowball is a check.") },
        { RO_SHUFFLE_GRASS_DROPS, Toggle("Shuffle Grass Drops", kSectionScenery, "Cutting each clump of grass is a check.") },
        { RO_SHUFFLE_TREE_DROPS, Toggle("Shuffle Tree Drops", kSectionScenery, "Bonking into each tree that shakes is a check.") },
        { RO_SHUFFLE_HIVE_DROPS, Toggle("Shuffle Beehive Drops", kSectionScenery, "Knocking down each beehive is a check.") },

        { RO_SHUFFLE_SWIM, Toggle("Shuffle Swim", kSectionItemPool, "Shuffles the ability to swim.") },
        { RO_SHUFFLE_OCARINA_BUTTONS, Toggle("Shuffle Ocarina Buttons", kSectionItemPool, "Shuffles the buttons used to play ocarina notes.") },
        { RO_SHUFFLE_SKELETON_KEY, Toggle("Shuffle Skeleton Key", kSectionItemPool, "Adds the Skeleton Key to the item pool; it grants every small key.") },
        { RO_SHUFFLE_TYCOON_WALLET, Toggle("Shuffle Tycoon's Wallet", kSectionItemPool, "Adds the Tycoon's Wallet to the item pool as a third progressive wallet upgrade.") },
        { RO_PURCHASE_INFINITE_RUPEES, Toggle("Repeatable Rupee Purchases", kSectionItemPool, "Rupees sold as a shop's stock can be bought any number of times per cycle.") },
        { RO_SHUFFLE_SONG_SUN, Toggle("Shuffle Sun's Song", kSectionItemPool, "Adds the Sun's Song to the item pool.") },
        { RO_SHUFFLE_SONG_DOUBLE_TIME, Toggle("Shuffle Song of Double Time", kSectionItemPool, "Adds the Song of Double Time to the item pool.") },
        { RO_SHUFFLE_SONG_INVERTED_TIME, Toggle("Shuffle Inverted Song of Time", kSectionItemPool, "Adds the Inverted Song of Time to the item pool.") },
#ifdef COMBO_BUILD
        { RO_SHUFFLE_SONG_WARP_SONGS, Toggle("Shuffle Ocarina of Time Warp Songs", kSectionItemPool, "Adds the six warp songs of Ocarina of Time to the item pool.") },
#endif
        { RO_SHUFFLE_SONG_SARIA, Toggle("Shuffle Saria's Song", kSectionItemPool, "Adds Saria's Song to the item pool; it hints a reachable item once.") },
        { RO_SHUFFLE_BOSS_SOULS, Toggle("Shuffle Boss Souls", kSectionItemPool, "Adds the souls of the five bosses to the item pool; a boss will not spawn without its soul.") },
        { RO_SHUFFLE_ENEMY_SOULS, Toggle("Shuffle Enemy Souls", kSectionItemPool, "Adds the souls of regular enemies to the item pool; an enemy is immune until its soul is found.") },
        { RO_PLENTIFUL_ITEMS, Toggle("Plentiful Items", kSectionItemPool, "Major items, masks and keys get an extra copy in the pool; lesser items may get one.") },
        { RO_ADDITIONAL_ITEMS, Toggle("Additional Items", kSectionItemPool, "Adds the extra copies of items listed in the Additional Items list of the rando menu. The list itself is not an Archipelago option.") },
        { RO_SHUFFLE_TRAPS, Toggle("Shuffle Traps", kSectionItemPool, "Adds trapped items to the pool.") },
        { RO_TRAP_AMOUNT, Range("Trap Amount", kSectionItemPool, "How many traps are shuffled into the item pool.", 1, kMaxTraps) },

        { RO_PLACEMENT_SMALL_KEYS, Choice("Small Keys", kSectionDungeonItems, "Where each dungeon's small keys may be placed.", Sorted(dungeonItemPlacementOptions)) },
        { RO_PLACEMENT_BOSS_KEYS, Choice("Boss Keys", kSectionDungeonItems, "Where each dungeon's boss key may be placed.", Sorted(dungeonItemPlacementOptions)) },
        { RO_PLACEMENT_STRAY_FAIRIES, Choice("Stray Fairies", kSectionDungeonItems, "Where each dungeon's stray fairies may be placed.", Sorted(dungeonItemPlacementOptions)) },
        { RO_STRAY_FAIRIES_REQUIRED, Range("Required Stray Fairies", kSectionDungeonItems, "Stray fairies needed for the corresponding Great Fairy check.", 1, STRAY_FAIRY_SCATTERED_TOTAL) },
        { RO_STRAY_FAIRIES_MAX, Range("Stray Fairies in the Pool", kSectionDungeonItems, "The most stray fairies that appear in the item pool, per dungeon.", 1, STRAY_FAIRY_SCATTERED_TOTAL) },

        { RO_CLOCK_SHUFFLE, Toggle("Shuffle Time", kSectionTime, "Breaks the three-day cycle into six half-days that must be found as items.") },
        { RO_CLOCK_SHUFFLE_PROGRESSIVE, Choice("Time Progression Mode", kSectionTime, "Whether the half-days come in a random order or progressively.", clockModes) },
        { RO_CLOCK_TERMINAL_TIME, Range("Final Hours Start Time", kSectionTime, "When the final hours begin once the owned half-days run out, in minutes after 00:00 (0 to 359).", 0, kLastClockMinute) },

        { RO_STARTING_RUPEES, Toggle("Start With a Full Wallet", kSectionStarting, "Start with a full wallet.") },
        { RO_STARTING_CONSUMABLES, Toggle("Start With Full Consumables", kSectionStarting, "Start with full Deku Sticks and Deku Nuts.") },
        { RO_STARTING_MAPS_AND_COMPASSES, Toggle("Start With Maps and Compasses", kSectionStarting, "Maps and compasses are enabled everywhere.") },
        { RO_STARTING_HEALTH, Range("Starting Hearts", kSectionStarting, "How many hearts you start with.", 1, kMaxStartingHearts) },

        { RO_HINTS_SPIDER_HOUSES, Toggle("Spider House Hints", kSectionHints, "Both Spider Houses are hinted.") },
        { RO_HINTS_GOSSIP_STONES, Toggle("Gossip Stone Hints", kSectionHints, "Each gossip stone gives a static hint about a random location.") },
        { RO_HINTS_GOSSIP_STONE_STRENGTH, Range("Gossip Stone Hint Strength", kSectionHints, "How strongly gossip stone hints favor important items: 0 treats all checks alike, 100 applies the full weights.", 0, kMaxHintStrength) },
        { RO_HINTS_PURCHASEABLE, Toggle("Purchasable Gossip Stone Hints", kSectionHints, "Gossip stones offer a hint for a rupee cost.") },
        { RO_HINTS_MOON_GOSSIP_STONES, Toggle("Moon Gossip Stone Hints", kSectionHints, "The gossip stones inside the moon trials hint the mask they describe.") },
        { RO_HINTS_BOSS_REMAINS, Toggle("Boss Remains Hints", kSectionHints, "The recruitment posters around Clock Town list where the boss remains are.") },
        { RO_HINTS_OATH_TO_ORDER, Toggle("Oath to Order Hint", kSectionHints, "Skull Kid on the Clock Tower rooftop hints the Oath to Order once the moon is reachable.") },
        { RO_HINTS_TRANSFORMATIONS, Toggle("Transformation Mask Hints", kSectionHints, "The sign in South Clock Town reveals where the transformation masks are.") },
        { RO_HINTS_SONG_OF_SOARING, Toggle("Song of Soaring Hint", kSectionHints, "Hints the location of the Song of Soaring.") },
        { RO_HINTS_HOOKSHOT, Toggle("Hookshot Hint", kSectionHints, "The Zora near Pirates' Fortress hints the location of the Hookshot.") },
        { RO_HINTS_BANK_SIGN, Toggle("Bank Reward Hint", kSectionHints, "The sign next to the bank hints the Piece of Heart check.") },

        { RO_SHUFFLE_TRIFORCE_PIECES, ComboOwned(Toggle("Triforce Hunt", kSectionGoal, "Set by the Ship2Ship goal.")) },
        { RO_TRIFORCE_PIECES_MAX, ComboOwned(Range("Shuffled Triforce Pieces", kSectionGoal, "Set by the Ship2Ship goal.", 1, kMaxTriforcePieces)) },
        { RO_TRIFORCE_PIECES_REQUIRED, ComboOwned(Range("Required Triforce Pieces", kSectionGoal, "Set by the Ship2Ship goal.", 1, kMaxTriforcePieces)) },
    };
    // clang-format on
    return table;
}

std::string DefaultProblem(const RandoStaticOption& option, const RandoOptionMeta& meta) {
    const int32_t value = static_cast<int32_t>(option.defaultValue);
    switch (meta.kind) {
        case OptionKind::Toggle:
            return value == 0 || value == 1 ? "" : "a toggle whose default is not 0 or 1";
        case OptionKind::Choice:
            return meta.labels.count(value) ? "" : "a choice whose default has no label";
        case OptionKind::Range:
            return value >= meta.min && value <= meta.max ? "" : "a range whose default is outside it";
    }
    return "an unknown kind";
}

const char* KindName(OptionKind kind) {
    switch (kind) {
        case OptionKind::Toggle:
            return "toggle";
        case OptionKind::Choice:
            return "choice";
        case OptionKind::Range:
            return "range";
    }
    return "";
}

nlohmann::json OptionSchema(const RandoStaticOption& option, const RandoOptionMeta& meta) {
    nlohmann::json entry = { { "id", option.name },
                             { "cvar", option.cvar },
                             { "default", option.defaultValue },
                             { "name", meta.displayName },
                             { "section", meta.section },
                             { "kind", KindName(meta.kind) },
                             { "description", meta.description },
                             { "comboOwned", meta.comboOwned } };
    if (meta.kind == OptionKind::Choice) {
        nlohmann::json values = nlohmann::json::array();
        for (const auto& [value, label] : meta.labels)
            values.push_back({ { "value", value }, { "name", label } });
        entry["values"] = values;
    }
    if (meta.kind == OptionKind::Range) {
        entry["min"] = meta.min;
        entry["max"] = meta.max;
    }
    return entry;
}

const char* StartingCategoryName(StartingItemCategory category) {
    switch (category) {
        case STARTING_ITEMS_INVENTORY:
            return "Inventory";
        case STARTING_ITEMS_MASK:
            return "Masks";
        case STARTING_ITEMS_QUEST:
            return "Quest";
        case STARTING_ITEMS_TRADE:
            return "Trade";
        case STARTING_ITEMS_MISC:
            return "Misc";
    }
    return "";
}

// The most of one item the rando menu lets the player add to the starting list (a Progressive Wallet may reach 3 with
// the Tycoon Wallet shuffled).
constexpr u8 kProgressiveWalletMostStarting = 3;

// The starting items list (a JSON array in the config, outside the options): its default kit, and every item the rando
// menu offers for it with how many of it the menu lets the player add. Names are the items' spoiler names, which is
// what the config stores.
nlohmann::json StartingItemsSchema() {
    nlohmann::json items = nlohmann::json::array();
    for (const auto& [category, offered] : StartingItemsMap) {
        for (const RandoItemId id : offered) {
            const auto item = Items.find(id);
            if (item == Items.end() || item->second.spoilerName[0] == '\0')
                continue;
            const auto most = MaxStartingItemsMap.find(id);
            u8 count = most == MaxStartingItemsMap.end() ? 1 : most->second;
            if (id == RI_PROGRESSIVE_WALLET)
                count = kProgressiveWalletMostStarting;
            items.push_back({ { "name", item->second.spoilerName },
                              { "label", item->second.name },
                              { "category", StartingCategoryName(category) },
                              { "max", count } });
        }
    }
    nlohmann::json kit = nlohmann::json::array();
    for (const RandoItemId id : DefaultStartingItems)
        kit.push_back(Items.at(id).spoilerName);
    return { { "default", kit }, { "items", items } };
}

std::string ErrorJson(const std::string& message) {
    return nlohmann::json{ { "error", message } }.dump();
}

} // namespace

const std::map<RandoOptionId, RandoOptionMeta>& OptionMetaTable() {
    static const std::map<RandoOptionId, RandoOptionMeta> table = BuildMetaTable();
    return table;
}

std::string DumpOptionSchema() {
    const auto& metaTable = OptionMetaTable();
    nlohmann::json options = nlohmann::json::array();
    for (const auto& [id, option] : Options) {
        const auto meta = metaTable.find(id);
        if (meta == metaTable.end())
            return ErrorJson(std::string(option.name) + " has no entry in OptionSchema.cpp");
        const std::string problem = DefaultProblem(option, meta->second);
        if (!problem.empty())
            return ErrorJson(std::string(option.name) + " is " + problem);
        options.push_back(OptionSchema(option, meta->second));
    }
    for (const auto& [id, meta] : metaTable) {
        if (Options.find(id) == Options.end())
            return ErrorJson(std::string(meta.displayName) + " has metadata but no option");
    }
    return nlohmann::json{ { "options", options }, { "startingItems", StartingItemsSchema() } }.dump();
}

} // namespace StaticData

} // namespace Rando
