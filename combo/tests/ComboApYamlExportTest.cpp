// combo/tests/ComboApYamlExportTest.cpp
//
// Tests for the Archipelago YAML export (combo/rando/ComboApYamlExport.h) against the apworld's own option schema
// (apworld/ship2ship/data/options_schema.json, compiled in): the slot name's rules, the file name, and what the menu's
// CVars become. Build and run: `cmake --build <dir> --target comboApYamlExportTest`, then run the exe; it exits 0 when
// every check passes.
//
// `comboApYamlExportTest --export <ship2ship.json> <slot name> <out.yaml>` instead writes the export of a config file,
// for scripts/ap/test_yaml_export.py, which loads it with the apworld's own option classes.
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#include "ComboTestCheck.h"
#include "rando/ComboApOptionsSchemaData.h"
#include "rando/ComboApYamlExport.h"

namespace {

using namespace ComboRando::ApYaml;
using Cvars = std::map<std::string, int>;

const nlohmann::json& Schema() {
    static const nlohmann::json schema = nlohmann::json::parse(ComboRando::EmbeddedApOptionsSchemaText());
    return schema;
}

Settings SettingsOf(const Cvars& cvars, std::vector<std::string> tricks = {}, StartingItemsList items = {}) {
    Settings settings;
    settings.isSet = [cvars](const std::string& cvar) {
        const auto it = cvars.find(cvar);
        return it != cvars.end() && it->second != 0;
    };
    settings.integer = [cvars](const std::string& cvar, int fallback) {
        const auto it = cvars.find(cvar);
        return it == cvars.end() ? fallback : it->second;
    };
    settings.enabledTrickTags = [tricks]() { return tricks; };
    settings.startingItems = [items]() { return items; };
    return settings;
}

Export Exported(const Cvars& cvars, std::vector<std::string> tricks = {}, StartingItemsList items = {}) {
    return Build(Schema(), SettingsOf(cvars, std::move(tricks), std::move(items)), "Waze-S2S", "0.3.1");
}

bool HasLine(const Export& exported, const std::string& line) {
    return exported.yaml.find("\n  " + line + "\n") != std::string::npos;
}

const nlohmann::json& OptionOf(const char* game, const std::string& key) {
    for (const auto& option : Schema().at(game).at("options")) {
        if (option.at("key") == key) {
            return option;
        }
    }
    static const nlohmann::json none;
    return none;
}

// ---- the slot name ----

void TestASlotNameFollowsArchipelagosRules() {
    CHECK(SlotNameProblem("Waze-S2S").empty());
    CHECK(SlotNameProblem("  Waze  ").empty());
    CHECK(SlotNameProblem("1234567890123456").empty());
    CHECK(!SlotNameProblem("12345678901234567").empty());
    CHECK(!SlotNameProblem("").empty());
    CHECK(!SlotNameProblem("   ").empty());
    CHECK(!SlotNameProblem("Link{player}").empty());
    CHECK(!SlotNameProblem("100%").empty());
    CHECK(!SlotNameProblem("Archipelago").empty());
    CHECK(!SlotNameProblem(std::string("tab\there")).empty());
}

void TestTheSlotNameLimitCountsCharactersNotBytes() {
    const std::string sixteen =
        "\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9"
        "\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9"; // 16 two-byte characters
    CHECK(CharacterCount(sixteen) == 16);
    CHECK(SlotNameProblem(sixteen).empty());
    CHECK(!SlotNameProblem(sixteen + "\xC3\xA9").empty());
}

void TestTheFileNameIsSafe() {
    CHECK(FileNameFor("Waze-S2S") == "Ship2Ship-Waze-S2S.yaml");
    CHECK(FileNameFor("a/b\\c:d*e?") == "Ship2Ship-a_b_c_d_e_.yaml");
    CHECK(FileNameFor(" Link. ") == "Ship2Ship-Link.yaml");
    CHECK(FileNameFor("\xC3\xA9") == "Ship2Ship-__.yaml"); // each byte of a character outside ASCII
    CHECK(FileNameFor("...") == "Ship2Ship-Player.yaml");
}

// ---- the file ----

void TestAnUntouchedMenuExportsTheDefaultsAndNoTypedOptions() {
    const Export exported = Exported({});
    CHECK(exported.typedOptions == 0);
    CHECK(exported.notes.empty());
    CHECK(exported.yaml.find("name: \"Waze-S2S\"\n") != std::string::npos);
    CHECK(exported.yaml.find("game: Ship2Ship\n") != std::string::npos);
    CHECK(exported.yaml.find("requires:\n  version: 0.6.8\n  game:\n    Ship2Ship: 0.3.1\n") != std::string::npos);
    CHECK(HasLine(exported, "goal: bosses"));
    CHECK(HasLine(exported, "games: both"));
    CHECK(HasLine(exported, "starting_game: ocarina_of_time"));
    CHECK(HasLine(exported, "shared_items: []"));
    CHECK(HasLine(exported, "unified_inventory: false"));
    CHECK(HasLine(exported, "form_logic_credit: false"));
    CHECK(HasLine(exported, "lost_woods_link: true")); // the Lost Woods link is on unless turned off
    CHECK(HasLine(exported, "mm_entrances: []"));
    CHECK(HasLine(exported, "cross_entrances: []"));
    CHECK(HasLine(exported, "cross_entrance_percent: 50"));
    CHECK(exported.yaml.find("oot_tricks") == std::string::npos);
    CHECK(exported.yaml.find("oot_settings") == std::string::npos);
}

void TestTheCrossGameOptionsFollowTheirCVars() {
    const Export exported = Exported({ { "gCombo.Rando.StartingGame", 2 },
                                       { "gCombo.Rando.UnifiedInventory", 1 },
                                       { "gCombo.Rando.FormLogicCredit", 1 },
                                       { "gCombo.LostWoodsLink", 0 },
                                       { "gCombo.Rando.Entrances.MM.Overworld", 1 },
                                       { "gCombo.Rando.Entrances.MM.Mixed", 1 },
                                       { "gCombo.Rando.Entrances.Cross.Dungeon", 1 },
                                       { "gCombo.Rando.Entrances.Cross.Percent", 80 } });
    CHECK(HasLine(exported, "starting_game: random"));
    CHECK(HasLine(exported, "unified_inventory: true"));
    CHECK(HasLine(exported, "form_logic_credit: true"));
    CHECK(HasLine(exported, "lost_woods_link: false"));
    CHECK(HasLine(exported, "mm_entrances:\n  - \"overworld\"\n  - \"mixed\""));
    CHECK(HasLine(exported, "cross_entrances:\n  - \"dungeon\""));
    CHECK(HasLine(exported, "cross_entrance_percent: 80"));
}

void TestAMajorasMaskStartIsWritten() {
    CHECK(HasLine(Exported({ { "gCombo.Rando.StartingGame", 1 } }), "starting_game: majoras_mask"));
}

void TestTheWarpSongsAreSixKeys() {
    const Export exported = Exported({ { "gCombo.Rando.Shared.WarpSongs", 1 }, { "gCombo.Rando.Shared.Bows", 1 } });
    for (const char* key : { "minuetOfForest", "boleroOfFire", "serenadeOfWater", "requiemOfSpirit", "nocturneOfShadow",
                             "preludeOfLight", "bows" }) {
        CHECK(exported.yaml.find(std::string("\n  - \"") + key + "\"\n") != std::string::npos);
    }
    CHECK(exported.yaml.find("\n  - \"bombBags\"\n") == std::string::npos);
}

void TestEverySharedFamilyHasAKey() {
    Cvars all;
    for (int i = 0; i < ComboRando::SF_COUNT; ++i) {
        all[ComboRando::SharedFamilyTable()[i].cvar] = 1;
    }
    const Export exported = Exported(all);
    size_t listed = 0;
    for (size_t at = exported.yaml.find("\n  - "); at != std::string::npos; at = exported.yaml.find("\n  - ", at + 1)) {
        ++listed;
    }
    CHECK(listed == static_cast<size_t>(ComboRando::SF_COUNT));
}

void TestATriforceHuntWritesItsPieces() {
    const Export hunt = Exported({ { "gCombo.Rando.TriforceHunt", 1 },
                                   { "gCombo.Rando.TriforceRequired", 20 },
                                   { "gCombo.Rando.TriforceTotal", 8 } });
    CHECK(HasLine(hunt, "goal: triforce_hunt"));
    CHECK(HasLine(hunt, "triforce_pieces_required: 20"));
    CHECK(HasLine(hunt, "triforce_pieces_total: 20")); // never fewer pieces than required
    const Export bosses = Exported({ { "gCombo.Rando.TriforceRequired", 20 } });
    CHECK(bosses.yaml.find("triforce_pieces") == std::string::npos);
}

void TestATypedOptionIsWrittenByItsNameAndOnlyWhenItDiffers() {
    const Export exported = Exported({ { "gRandoSettings.ClosedForest", 1 },
                                       { "gRandoSettings.MedallionLockedTrials", 1 },
                                       { "gRandoSettings.StoneCount", 2 },
                                       { "gRando.Options.RO_ACCESS_DUNGEONS", 2 },
                                       { "gRando.Options.RO_CLOCK_SHUFFLE", 0 } });
    CHECK(HasLine(exported, "oot_closed_forest: \"deku_only\""));
    CHECK(HasLine(exported, "oot_medallion_locked_trials: true"));
    CHECK(HasLine(exported, "oot_stone_count: 2"));
    CHECK(HasLine(exported, "mm_access_dungeons: \"requires_only_transformation\""));
    CHECK(exported.yaml.find("mm_clock_shuffle") == std::string::npos); // its default
    CHECK(exported.typedOptions == 4);
}

// What the YAML should say for each value an option can take: the CVar's number, the option's own value and its name.
struct Value {
    int cvar;
    int option;
    std::string text;
};

std::vector<Value> ValuesOf(const nlohmann::json& option) {
    const std::string kind = option.at("kind");
    std::vector<Value> values;
    if (kind == "toggle") {
        values = { { 0, 0, "false" }, { 1, 1, "true" } };
    } else if (kind == "choice") {
        for (const auto& choice : option.at("choices")) {
            values.push_back(
                { choice.at("value"), choice.at("value"), "\"" + choice.at("name").get<std::string>() + "\"" });
        }
    } else {
        const auto& range = option.at("range");
        const int step = range.at("step");
        for (int n = range.at("first"); n <= range.at("last").get<int>(); n += step) {
            values.push_back(
                { range.at("cvarFirst").get<int>() + (n - range.at("first").get<int>()) / step, n, std::to_string(n) });
        }
    }
    return values;
}

void TestEveryTypedOptionRoundTripsEveryValue() {
    int checked = 0;
    for (const char* game : { "oot", "mm" }) {
        for (const auto& option : Schema().at(game).at("options")) {
            for (const Value& value : ValuesOf(option)) {
                const Export exported = Exported({ { option.at("cvar").get<std::string>(), value.cvar } });
                const bool isDefault = value.option == option.at("default").get<int>();
                CHECK(HasLine(exported, option.at("key").get<std::string>() + ": " + value.text) == !isDefault);
                CHECK(exported.typedOptions == (isDefault ? 0 : 1));
                ++checked;
            }
        }
    }
    CHECK(checked > 1000);
}

void TestAValueTheSchemaHasNoPlaceForIsLeftOutWithANote() {
    const Export outOfRange = Exported({ { "gRandoSettings.StoneCount", 99 } });
    CHECK(outOfRange.yaml.find("\n  oot_stone_count:") == std::string::npos);
    CHECK(outOfRange.notes.size() == 1);
    const Export unknownChoice = Exported({ { "gRandoSettings.ClosedForest", 9 } });
    CHECK(unknownChoice.yaml.find("\n  oot_closed_forest:") == std::string::npos);
    CHECK(unknownChoice.notes.size() == 1);
    const Export notAToggle = Exported({ { "gRandoSettings.MedallionLockedTrials", 7 } });
    CHECK(notAToggle.notes.size() == 1);
}

void TestTricksAreWrittenByTagAndUnknownOnesAreTold() {
    const Export exported = Exported({}, { "VisCol", "NoSoA", "NotATrick" });
    CHECK(HasLine(exported, "oot_tricks:\n  - \"NoSoA\"\n  - \"VisCol\""));
    CHECK(exported.notes.size() == 1);
    CHECK(exported.notes[0].find("NotATrick") != std::string::npos);
}

void TestSettingsTheWorldCannotTakeAreNotExportedButTold() {
    const Export exported = Exported({ { "gRandoSettings.NoLogic", 1 },
                                       { "gRandoSettings.WinconStoneCount", 3 },
                                       { "gRando.Options.RO_TRIFORCE_PIECES_MAX", 4 },
                                       { "gCombo.Rando.Games", 1 } });
    CHECK(exported.notes.size() == 4);
    CHECK(exported.yaml.find("# Not exported: gRandoSettings.NoLogic") != std::string::npos);
    CHECK(HasLine(exported, "games: both"));
}

void TestTheSchemaNamesOptionsWhoseKeysAreUnique() {
    std::map<std::string, int> keys;
    for (const char* game : { "oot", "mm" }) {
        for (const auto& option : Schema().at(game).at("options")) {
            ++keys[option.at("key")];
        }
    }
    CHECK(keys.size() > 300);
    for (const auto& [key, count] : keys) {
        CHECK(count == 1);
    }
    CHECK(!OptionOf("oot", "oot_closed_forest").is_null());
}

// ---- from a config file ----

void TestAConfigFilesCVarsAreReadByTheirDottedNames() {
    const nlohmann::json config = {
        { "CVars",
          { { "gCombo", { { "Rando", { { "StartingGame", 2 }, { "Shared", { { "Bows", 1 } } } } } } },
            { "gRandoSettings", { { "ClosedForest", 1 }, { "EnabledTricks", "VisCol," } } } } }
    };
    const ConfigSettings file(config, TagsOfPlainCsv);
    const Export exported = Build(Schema(), file.View(), "Waze-S2S", "0.3.1");
    CHECK(HasLine(exported, "starting_game: random"));
    CHECK(HasLine(exported, "oot_closed_forest: \"deku_only\""));
    CHECK(HasLine(exported, "oot_tricks:\n  - \"VisCol\""));
    CHECK(exported.yaml.find("\n  - \"bows\"\n") != std::string::npos);
}

void TestAnEmptiedListInAConfigFileIsToldAboutButAnEmptyTextIsNot() {
    const nlohmann::json config = { { "CVars",
                                      { { "gRando", { { "ExcludedChecks", nullptr } } },
                                        { "gRandoSettings", { { "ExcludedLocations", "" }, { "NoLogic", 0 } } } } } };
    const ConfigSettings file(config, TagsOfPlainCsv);
    const Export exported = Build(Schema(), file.View(), "Waze-S2S", "0.3.1");
    CHECK(exported.notes.size() == 1);
    CHECK(exported.notes[0].find("gRando.ExcludedChecks") == 0);
}

// ---- Majora's Mask starting items ----

StartingItemsList Listed(std::vector<std::string> names) {
    return { true, std::move(names) };
}

void TestNoStartingItemsListWritesNothing() {
    const Export exported = Exported({});
    CHECK(exported.yaml.find("mm_starting_items") == std::string::npos);
    CHECK(exported.notes.empty());
}

void TestTheGamesOwnKitWritesNothing() {
    const Export exported =
        Exported({}, {}, Listed({ "RI_SONG_TIME", "RI_OCARINA", "RI_SHIELD_HERO", "RI_PROGRESSIVE_SWORD" }));
    CHECK(exported.yaml.find("mm_starting_items") == std::string::npos);
}

void TestAnEmptiedListStartsWithNothing() {
    const Export exported = Exported({}, {}, Listed({}));
    CHECK(HasLine(exported, "mm_starting_items: {}"));
    CHECK(exported.typedOptions == 1);
}

void TestACustomListIsWrittenAsCountsInTheMenusOrder() {
    const Export exported =
        Exported({}, {}, Listed({ "RI_HOOKSHOT", "RI_PROGRESSIVE_SWORD", "RI_PROGRESSIVE_SWORD", "RI_OCARINA" }));
    CHECK(
        HasLine(exported,
                "mm_starting_items:\n    \"RI_OCARINA\": 1\n    \"RI_HOOKSHOT\": 1\n    \"RI_PROGRESSIVE_SWORD\": 2"));
    CHECK(exported.notes.empty());
    CHECK(exported.typedOptions == 1);
}

void TestAnItemTheMenuDoesNotOfferOrTooManyOfOneAreToldAbout() {
    const Export exported = Exported({}, {}, Listed({ "RI_OCARINA", "RI_OCARINA", "RI_NOT_AN_ITEM" }));
    CHECK(exported.notes.size() == 2);
    CHECK(HasLine(exported, "mm_starting_items:\n    \"RI_OCARINA\": 1"));
    CHECK(exported.yaml.find("\n    \"RI_NOT_AN_ITEM\"") == std::string::npos);
}

void TestEveryStartingItemTheMenuOffersIsKnown() {
    const nlohmann::json& items = Schema().at("mm").at("startingItems");
    CHECK(items.at("items").size() > 50);
    for (const auto& item : items.at("items")) {
        CHECK(item.at("max").get<int>() >= 1);
        const Export exported = Exported({}, {}, Listed({ item.at("key").get<std::string>() }));
        CHECK(exported.notes.empty());
    }
    CHECK(items.at("default").is_array() && items.at("default").size() == 4); // the game's own kit
    for (const auto& name : items.at("default")) {
        CHECK(!name.get<std::string>().empty());
    }
}

void TestAConfigFilesStartingItemsListIsRead() {
    const auto exportOf = [](const nlohmann::json& list, bool present) {
        nlohmann::json gRando = nlohmann::json::object();
        if (present) {
            gRando["StartingItems"] = list;
        }
        const nlohmann::json config = { { "CVars", { { "gRando", gRando } } } };
        const ConfigSettings file(config, TagsOfPlainCsv);
        return Build(Schema(), file.View(), "Waze-S2S", "0.3.1");
    };
    CHECK(exportOf(nullptr, false).yaml.find("mm_starting_items") == std::string::npos); // absent: the game's kit
    CHECK(HasLine(exportOf(nullptr, true), "mm_starting_items: {}"));                    // null: nothing
    CHECK(HasLine(exportOf(nlohmann::json::array(), true), "mm_starting_items: {}"));    // []: nothing
    CHECK(HasLine(exportOf(nlohmann::json::array({ "RI_HOOKSHOT" }), true),
                  "mm_starting_items:\n    \"RI_HOOKSHOT\": 1"));
    CHECK(exportOf("text", true).yaml.find("mm_starting_items") == std::string::npos); // the game clears text
}

int ExportConfig(const std::string& configPath, const std::string& slot, const std::string& outPath) {
    nlohmann::json config;
    std::string error = SlotNameProblem(slot);
    if (error.empty()) {
        ConfigSettings::Load(configPath, config, error);
    }
    if (!error.empty()) {
        std::cerr << error << "\n";
        return 2;
    }
    const ConfigSettings file(config, TagsOfPlainCsv);
    std::ofstream(outPath, std::ios::trunc | std::ios::binary)
        << Build(Schema(), file.View(), slot, COMBO_SHIP2SHIP_VERSION).yaml;
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 5 && std::string(argv[1]) == "--export") {
        return ExportConfig(argv[2], argv[3], argv[4]);
    }
    TestASlotNameFollowsArchipelagosRules();
    TestTheSlotNameLimitCountsCharactersNotBytes();
    TestTheFileNameIsSafe();
    TestAnUntouchedMenuExportsTheDefaultsAndNoTypedOptions();
    TestTheCrossGameOptionsFollowTheirCVars();
    TestAMajorasMaskStartIsWritten();
    TestTheWarpSongsAreSixKeys();
    TestEverySharedFamilyHasAKey();
    TestATriforceHuntWritesItsPieces();
    TestATypedOptionIsWrittenByItsNameAndOnlyWhenItDiffers();
    TestEveryTypedOptionRoundTripsEveryValue();
    TestAValueTheSchemaHasNoPlaceForIsLeftOutWithANote();
    TestTricksAreWrittenByTagAndUnknownOnesAreTold();
    TestSettingsTheWorldCannotTakeAreNotExportedButTold();
    TestTheSchemaNamesOptionsWhoseKeysAreUnique();
    TestAConfigFilesCVarsAreReadByTheirDottedNames();
    TestAnEmptiedListInAConfigFileIsToldAboutButAnEmptyTextIsNot();
    TestNoStartingItemsListWritesNothing();
    TestTheGamesOwnKitWritesNothing();
    TestAnEmptiedListStartsWithNothing();
    TestACustomListIsWrittenAsCountsInTheMenusOrder();
    TestAnItemTheMenuDoesNotOfferOrTooManyOfOneAreToldAbout();
    TestEveryStartingItemTheMenuOffersIsKnown();
    TestAConfigFilesStartingItemsListIsRead();
    if (ComboTest::gFailures != 0) {
        std::cerr << ComboTest::gFailures << " of " << ComboTest::gChecks << " checks failed\n";
        return 1;
    }
    std::cout << "all " << ComboTest::gChecks << " checks passed\n";
    return 0;
}
