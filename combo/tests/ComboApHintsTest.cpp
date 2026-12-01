// combo/tests/ComboApHintsTest.cpp
//
// Tests for the in-game hints of an Archipelago slot (CrossHints.h Generate with an ApHintWorld, ComboPlaythrough.h
// ItemsOutsideWorld and the pare-down's start items), against synthetic hint data and fake logic oracles, so no game
// module is needed. Build and run: `cmake --build <dir> --target comboApHintsTest`, then run the exe; it exits 0 when
// every check passes.
#include <algorithm>
#include <iostream>
#include <string>
#include <vector>

#include "rando/CrossHints.h"
#include "ComboTestCheck.h"

namespace {

using nlohmann::json;
using namespace ComboRando;

constexpr uint32_t kSeed = 4242;
constexpr int kStones = 12;
constexpr int kStrongDistribution = 2;
constexpr int kVeryStrongDistribution = 3;
constexpr int kClearClarity = 2;

json Text(const std::string& en) {
    return { { "clear", { { "en", en }, { "de", en }, { "fr", en } } } };
}

struct CheckRow {
    const char* name;
    const char* area;
    bool dungeon;
};

// The OoT hint data: its options, stones, checks and the templates the hints are made of.
json OotHintDump(int distribution, const json& optionOverrides = json::object()) {
    json options = { { "gossipStoneHints", 1 },
                     { "hintClarity", kClearClarity },
                     { "hintDistribution", distribution },
                     { "ganondorfHint", 0 },
                     { "totAltarHint", 0 },
                     { "sheikLaHint", 0 },
                     { "shuffleMasterSword", 0 },
                     { "startingMasterSword", 0 } };
    options.update(optionOverrides);
    json stones = json::array();
    for (int i = 0; i < kStones; ++i)
        stones.push_back("Stone " + std::to_string(i));
    const CheckRow rows[] = { { "Kokiri Chest", "Kokiri Forest", false },
                              { "Lake Chest", "Lake Hylia", false },
                              { "Lake Gift", "Lake Hylia", false },
                              { "Desert Chest", "Desert Colossus", false },
                              { "Temple Chest", "Forest Temple", true } };
    json checks = json::array();
    for (const CheckRow& row : rows)
        checks.push_back({ { "name", row.name },
                           { "area", row.area },
                           { "dungeon", row.dungeon },
                           { "overworld", !row.dungeon },
                           { "song", false },
                           { "locationHint", Text(std::string("[[1]] lies in ") + row.name) } });
    return { { "options", options },
             { "stones", stones },
             { "checks", checks },
             { "items", json::array({ { { "name", "Boomerang" }, { "hint", Text("the Boomerang") } },
                                      { { "name", "Light Arrows" }, { "hint", Text("the Light Arrows") } },
                                      { { "name", "Blue Rupee" }, { "hint", Text("a Blue Rupee") } } }) },
             { "hintTextTable",
               { { "RHT_FOOLISH", Text("plundering [[1]] is foolish") },
                 { "RHT_WAY_OF_THE_HERO", Text("[[1]] is on the way of the hero") },
                 { "RHT_CAN_BE_FOUND_AT", Text("[[1]] can be found at [[2]]") },
                 { "RHT_HOARDS", Text("[[2]] hoards [[1]]") },
                 { "RHT_GANONDORF_HINT_LA_ONLY", Text("the arrows are in [[1]]") },
                 { "RHT_SHEIK_HINT_LA_ONLY", Text("Sheik: the arrows are in [[1]]") },
                 { "RHT_JUNK_ONE", Text("junk") } } },
             { "alwaysHintChecks", json::array() },
             { "hintAccessibleChecks", json::array() },
             { "requiredTrials", json::array() } };
}

json OotDump() {
    return { { "pool", json::array({ { { "name", "Boomerang" }, { "advancement", true }, { "major", false } },
                                     { { "name", "Light Arrows" }, { "advancement", true }, { "major", true } },
                                     { { "name", "Blue Rupee" }, { "advancement", false }, { "major", false } } }) },
             { "fixed", json::array() } };
}

json MmDump() {
    return { { "pool", json::array({ { { "name", "Hookshot" }, { "advancement", true }, { "major", true } } }) },
             { "fixed", json::array() },
             { "locationHints", { { "MM Chest", "in Clock Town" } } },
             { "items",
               json::array({ { { "name", "Hookshot" }, { "displayName", "Hookshot" }, { "weightClass", 1 } } }) } };
}

json Other(const char* game, const char* check, const char* player, const char* item, bool advancement) {
    return { { "game", game },
             { "check", check },
             { "player", player },
             { "item", item },
             { "advancement", advancement },
             { "class", advancement ? kApClassProgression : kApClassFiller } };
}

// A world where the hint-relevant checks hold these items. "Blue Rupee" is the native junk standing in for another
// player's item.
json Spoiler(const json& ootPlacements) {
    return { { "oot", ootPlacements },
             { "mm", { { "MM Chest", "Hookshot" } } },
             { "foreign", json::array() },
             { "startKnown", json::array() } };
}

json Hints(const json& hintDump, const json& ootPlacements, const RequirednessResult& requiredness,
           const ApHintWorld* ap, uint32_t seed = kSeed) {
    return Generate(seed, OotDump().dump(), hintDump.dump(), MmDump().dump(), json::array(),
                    Spoiler(ootPlacements).dump(), requiredness, COMBO_GAMES_BOTH, ap);
}

std::vector<std::string> OotMessages(const json& hints) {
    std::vector<std::string> out;
    for (const auto& entry : hints["oot"])
        for (const auto& message : entry["messages"])
            out.push_back(message["en"].get<std::string>());
    return out;
}

bool AnyContains(const std::vector<std::string>& messages, const std::string& needle) {
    return std::any_of(messages.begin(), messages.end(),
                       [&](const std::string& m) { return m.find(needle) != std::string::npos; });
}

size_t CountContaining(const std::vector<std::string>& messages, const std::string& needle) {
    return static_cast<size_t>(std::count_if(
        messages.begin(), messages.end(), [&](const std::string& m) { return m.find(needle) != std::string::npos; }));
}

ApHintWorld WorldWith(const json& others, const StartItems& outside = {}) {
    return MakeApHintWorld(others, outside);
}

// A location holding another player's item is hinted as that item with its owner, in OoT's stones and in MM's gossip
// pool, and never as the native junk standing in for it.
void TestAnotherPlayersItemIsHintedWithItsOwner() {
    const json others = json::array({ Other("oot", "Kokiri Chest", "Player2", "Hookshot (MM)", true) });
    const ApHintWorld ap = WorldWith(others);
    const json placements = { { "Kokiri Chest", "Blue Rupee" }, { "Temple Chest", "Boomerang" } };
    const json hints = Hints(OotHintDump(kStrongDistribution), placements, {}, &ap);
    const std::vector<std::string> messages = OotMessages(hints);
    CHECK(AnyContains(messages, "Player2's Hookshot"));
    CHECK(!AnyContains(messages, "Blue Rupee"));
    bool inMmPool = false;
    for (const auto& entry : hints["mm"]["gossipPool"])
        inMmPool |= entry["text"].get<std::string>().find("Player2's Hookshot can be found at") != std::string::npos;
    CHECK(inMmPool);
    CHECK(hints["oot"].is_array() && hints["mm"].is_object()); // both games' payloads exist, which turns the hints on
}

// Another player's item that is not progression is not a hint target.
void TestAnotherPlayersFillerIsNotHinted() {
    const json others = json::array({ Other("oot", "Kokiri Chest", "Player2", "Rupees", false) });
    const ApHintWorld ap = WorldWith(others);
    const json placements = { { "Kokiri Chest", "Blue Rupee" }, { "Temple Chest", "Boomerang" } };
    const json hints = Hints(OotHintDump(kStrongDistribution), placements, {}, &ap);
    CHECK(!AnyContains(OotMessages(hints), "Player2"));
}

// An always-hint check that holds another player's item says that item, not its junk stand-in.
void TestAlwaysHintNamesTheOtherPlayersItem() {
    const json others = json::array({ Other("oot", "Kokiri Chest", "Player2", "Rupees", false) });
    const ApHintWorld ap = WorldWith(others);
    json hintDump = OotHintDump(kStrongDistribution);
    hintDump["alwaysHintChecks"] = json::array({ "Kokiri Chest" });
    const json placements = { { "Kokiri Chest", "Blue Rupee" }, { "Temple Chest", "Boomerang" } };
    const std::vector<std::string> messages = OotMessages(Hints(hintDump, placements, {}, &ap));
    CHECK(AnyContains(messages, "Player2's Rupees lies in Kokiri Chest"));
    CHECK(!AnyContains(messages, "Blue Rupee"));
}

// An area holding another player's advancement item is not foolish, though nothing of this slot's there is required;
// an area with only this slot's unneeded items still is.
void TestAreaWithAnotherPlayersProgressionIsNotFoolish() {
    const json others = json::array({ Other("oot", "Lake Gift", "Player2", "Hookshot (MM)", true) });
    const ApHintWorld ap = WorldWith(others);
    const json placements = { { "Lake Chest", "Boomerang" },
                              { "Lake Gift", "Blue Rupee" },
                              { "Desert Chest", "Boomerang" } };
    RequirednessResult requiredness;
    requiredness.requiredByCheck = { { "oot:Lake Chest", false }, { "oot:Desert Chest", false } };
    requiredness.areaHasRequired = { { "oot:Lake Hylia", false }, { "oot:Desert Colossus", false } };
    const std::vector<std::string> messages =
        OotMessages(Hints(OotHintDump(kVeryStrongDistribution), placements, requiredness, &ap));
    CHECK(AnyContains(messages, "plundering Desert Colossus is foolish"));
    CHECK(!AnyContains(messages, "plundering Lake Hylia is foolish"));
}

// Without the other player's item the same lake is foolish: it is that item, and only that, that clears it.
void TestTheSameAreaIsFoolishWithoutIt() {
    const ApHintWorld ap = WorldWith(json::array());
    const json placements = { { "Lake Chest", "Boomerang" },
                              { "Lake Gift", "Blue Rupee" },
                              { "Desert Chest", "Boomerang" } };
    RequirednessResult requiredness;
    requiredness.requiredByCheck = { { "oot:Lake Chest", false }, { "oot:Desert Chest", false } };
    requiredness.areaHasRequired = { { "oot:Lake Hylia", false }, { "oot:Desert Colossus", false } };
    const std::vector<std::string> messages =
        OotMessages(Hints(OotHintDump(kVeryStrongDistribution), placements, requiredness, &ap));
    CHECK(AnyContains(messages, "plundering Lake Hylia is foolish"));
}

// A required item of this slot makes its area Way of the Hero.
void TestRequiredItemMakesItsAreaWayOfTheHero() {
    const ApHintWorld ap = WorldWith(json::array());
    const json placements = { { "Lake Chest", "Light Arrows" }, { "Desert Chest", "Boomerang" } };
    RequirednessResult requiredness;
    requiredness.requiredByCheck = { { "oot:Lake Chest", true }, { "oot:Desert Chest", false } };
    requiredness.areaHasRequired = { { "oot:Lake Hylia", true }, { "oot:Desert Colossus", false } };
    const std::vector<std::string> messages =
        OotMessages(Hints(OotHintDump(kVeryStrongDistribution), placements, requiredness, &ap));
    CHECK(AnyContains(messages, "Lake Hylia is on the way of the hero"));
}

// Light Arrows in another world: Ganondorf's and Sheik's hints say so instead of vanishing, and MM's NPC hints for an
// MM item that went elsewhere name no check.
void TestItemsInOtherWorldsAreNamedAsSuch() {
    const json hintOptions = { { "ganondorfHint", 1 }, { "sheikLaHint", 1 } };
    const json placements = { { "Lake Chest", "Boomerang" } };
    StartItems outside;
    outside.oot = { "Light Arrows" };
    outside.mm = { "Hookshot" };
    const ApHintWorld ap = WorldWith(json::array(), outside);
    const json hints = Hints(OotHintDump(kStrongDistribution, hintOptions), placements, {}, &ap);
    const std::vector<std::string> messages = OotMessages(hints);
    CHECK(AnyContains(messages, "the arrows are in another world"));
    CHECK(AnyContains(messages, "Sheik: the arrows are in another world"));
    CHECK(hints["mm"]["itemLocations"]["Hookshot"] == "in another world");

    // A normal seed: nothing says where an item that is in no check is.
    const json normal = Hints(OotHintDump(kStrongDistribution, hintOptions), placements, {}, nullptr);
    CHECK(!AnyContains(OotMessages(normal), "arrows"));
    CHECK(!normal["mm"]["itemLocations"].contains("Hookshot"));
}

// The same seed gives the same hints, and a slot with nothing of another player's is hinted as a normal seed is.
void TestHintsAreDeterministicAndMatchANormalSeedWithoutOthers() {
    const json others = json::array({ Other("oot", "Kokiri Chest", "Player2", "Hookshot (MM)", true) });
    const ApHintWorld ap = WorldWith(others);
    const json placements = { { "Kokiri Chest", "Blue Rupee" }, { "Temple Chest", "Boomerang" } };
    const json first = Hints(OotHintDump(kStrongDistribution), placements, {}, &ap);
    const json second = Hints(OotHintDump(kStrongDistribution), placements, {}, &ap);
    CHECK(first.dump() == second.dump());
    CHECK(Hints(OotHintDump(kStrongDistribution), placements, {}, &ap, kSeed + 1).dump() != first.dump());

    const ApHintWorld nothingElsewhere = WorldWith(json::array());
    const json ownPlacements = { { "Kokiri Chest", "Boomerang" }, { "Temple Chest", "Light Arrows" } };
    CHECK(Hints(OotHintDump(kStrongDistribution), ownPlacements, {}, &nothingElsewhere).dump() ==
          Hints(OotHintDump(kStrongDistribution), ownPlacements, {}, nullptr).dump());
}

// ---- the pare-down and the items outside the world ----

std::vector<std::string> gOotOwned;
std::string gReachable;

void ResetOot() {
    gOotOwned.clear();
}
void ResetMm() {
}
void SetOotOwned(const char* arrayJson) {
    for (const auto& name : json::parse(arrayJson))
        gOotOwned.push_back(name.get<std::string>());
}
void SetMmOwned(const char*) {
}
bool Owns(const char* name) {
    return std::find(gOotOwned.begin(), gOotOwned.end(), name) != gOotOwned.end();
}

// Ganon needs the Master Sword, which sits at the temple, and a Hookshot, which this slot's other worlds hold.
const char* OotReachable() {
    json out = json::array({ "Temple Chest", "Side Chest" });
    if (Owns("Master Sword") && Owns("Hookshot"))
        out.push_back("Ganon");
    gReachable = out.dump();
    return gReachable.c_str();
}
const char* MmReachable() {
    gReachable = json::array({ "Moon Majora Pot 01" }).dump();
    return gReachable.c_str();
}
void PlaceNothing(const char*, const char*) {
}
uint8_t PortalOpen() {
    return 1;
}

const OracleFns kOot{ ResetOot, SetOotOwned, OotReachable, PlaceNothing, PortalOpen, nullptr };
const OracleFns kMm{ ResetMm, SetMmOwned, MmReachable, PlaceNothing, nullptr, nullptr };

const char* kWalkSpoiler =
    R"({"oot": {"Temple Chest": "Master Sword", "Side Chest": "Boomerang"}, "mm": {}, "foreign": []})";
const char* kWalkOotDump = R"({"pool": [{"name": "Master Sword", "advancement": true},
                                        {"name": "Boomerang", "advancement": true}]})";

RequirednessResult PareDown(const StartItems& start) {
    return PareDownPlaythrough(kWalkSpoiler, kOot, kMm, nullptr, kWalkOotDump, "{}", {}, {}, OotOnlyGanonGoal,
                               /*portalGated*/ true, /*mmStart*/ false, nullptr, start);
}

// The Hookshot is in another world: with it owned from the start the walk wins, and only what the win needs is
// required. Without it the walk cannot win, and the result says so instead of calling every item required.
void TestPareDownIsOptimisticAboutItemsInOtherWorlds() {
    StartItems outside;
    outside.oot = { "Hookshot" };
    const RequirednessResult withHookshot = PareDown(outside);
    CHECK(withHookshot.baselineWon);
    CHECK(withHookshot.requiredByCheck.at("oot:Temple Chest"));
    CHECK(!withHookshot.requiredByCheck.at("oot:Side Chest"));

    const RequirednessResult without = PareDown({});
    CHECK(!without.baselineWon);
}

// The pool items no placement holds, per game: what is not here went to another world. Junk that never gates logic is
// left out.
void TestItemsOutsideTheWorldAreThePoolMinusThePlacements() {
    CrossWorldSession session(kOot, kMm, 1u, OotAccess::ALL_REACHABLE, CwGoal{}, GAME_OOT, 0u, COMBO_GAMES_BOTH);
    session.advItems = { { GAME_OOT, "Master Sword", true, CwCat::MAJOR },
                         { GAME_OOT, "Hookshot", true, CwCat::MAJOR },
                         { GAME_OOT, "Hookshot", true, CwCat::MAJOR },
                         { GAME_MM, "Hookshot", true, CwCat::MAJOR } };
    session.junkItems = { { GAME_OOT, "Blue Rupee", false, CwCat::JUNK },
                          { GAME_MM, "Heart Piece", false, CwCat::HEALTH } };
    const std::vector<CwPlacement> placements = {
        { { GAME_OOT, "Temple Chest" }, { GAME_OOT, "Master Sword", true, CwCat::MAJOR } },
        { { GAME_OOT, "Side Chest" }, { GAME_OOT, "Hookshot", true, CwCat::MAJOR } },
    };
    const StartItems outside = ItemsOutsideWorld(session, placements);
    CHECK((outside.oot == std::vector<std::string>{ "Hookshot" }));
    CHECK((outside.mm == std::vector<std::string>{ "Hookshot", "Heart Piece" }));
}

} // namespace

int main() {
    TestAnotherPlayersItemIsHintedWithItsOwner();
    TestAnotherPlayersFillerIsNotHinted();
    TestAlwaysHintNamesTheOtherPlayersItem();
    TestAreaWithAnotherPlayersProgressionIsNotFoolish();
    TestTheSameAreaIsFoolishWithoutIt();
    TestRequiredItemMakesItsAreaWayOfTheHero();
    TestItemsInOtherWorldsAreNamedAsSuch();
    TestHintsAreDeterministicAndMatchANormalSeedWithoutOthers();
    TestPareDownIsOptimisticAboutItemsInOtherWorlds();
    TestItemsOutsideTheWorldAreThePoolMinusThePlacements();
    if (ComboTest::gFailures != 0) {
        std::cerr << ComboTest::gFailures << " of " << ComboTest::gChecks << " checks failed\n";
        return 1;
    }
    std::cout << "all " << ComboTest::gChecks << " checks passed\n";
    return 0;
}
