// combo/tests/ComboApServerHintsTest.cpp
//
// Tests for the server's hints (combo/net/ComboApHints.h): how the stored list parses, what a hint says in the game and
// in the tracker, and which hints a new list makes news of. Build and run: `cmake --build <dir> --target
// comboApServerHintsTest`, then run the exe; it exits 0 when every check passes.
#include <map>
#include <string>
#include <vector>

#include "net/ComboApHints.h"
#include "ComboTestCheck.h"

namespace {

using nlohmann::json;
using namespace ComboApHints;

constexpr int kSelf = 1;
constexpr int kZelda = 2;
constexpr int kImpa = 3;
constexpr int64_t kHookshot = 1000;
constexpr int64_t kWellChest = 2000;
constexpr int64_t kBow = 1001;
constexpr int64_t kLakeChest = 2001;

// A room of three players; slot 1 is us.
class FakeRoom final : public ComboApConsole::NameSource {
  public:
    std::optional<std::string> PlayerName(int slot) const override {
        const std::map<int, std::string> players = { { kSelf, "Link" }, { kZelda, "Zelda" }, { kImpa, "Impa^" } };
        const auto it = players.find(slot);
        return it == players.end() ? std::nullopt : std::optional<std::string>(it->second);
    }
    std::optional<std::string> ItemName(int64_t id, int) const override {
        const std::map<int64_t, std::string> items = { { kHookshot, "Progressive Hookshot (OoT)" },
                                                       { kBow, "Bow (MM)" } };
        const auto it = items.find(id);
        return it == items.end() ? std::nullopt : std::optional<std::string>(it->second);
    }
    std::optional<std::string> LocationName(int64_t id, int) const override {
        const std::map<int64_t, std::string> places = { { kWellChest, "Kakariko Well Chest (OoT)" },
                                                        { kLakeChest, "Lake Hylia Chest" } };
        const auto it = places.find(id);
        return it == places.end() ? std::nullopt : std::optional<std::string>(it->second);
    }
    bool ConcernsSelf(int slot) const override {
        return slot == kSelf;
    }
};

json StoredHint(int receiver, int finder, int64_t item, int64_t location, bool found = false, int status = 0) {
    return { { "class", "Hint" },          { "receiving_player", receiver },
             { "finding_player", finder }, { "item", item },
             { "location", location },     { "found", found },
             { "entrance", "" },           { "item_flags", 1 },
             { "status", status } };
}

Hint ParseOne(const json& stored) {
    Hint hint;
    CHECK(ParseHint(stored, FakeRoom(), hint));
    return hint;
}

// ---- parsing ----

void TestAHintResolvesItsNamesAndWhoItConcerns() {
    const Hint hint = ParseOne(StoredHint(kSelf, kZelda, kHookshot, kWellChest));
    CHECK(hint.receiverName == "Link" && hint.finderName == "Zelda");
    CHECK(hint.itemName == "Progressive Hookshot (OoT)" && hint.locationName == "Kakariko Well Chest (OoT)");
    CHECK(hint.receiverIsSelf && !hint.finderIsSelf);
    CHECK(!hint.found && hint.itemFlags == 1);
}

void TestFoundComesFromTheFlagOrTheStatus() {
    CHECK(ParseOne(StoredHint(kSelf, kZelda, kHookshot, kWellChest, true)).found);
    CHECK(ParseOne(StoredHint(kSelf, kZelda, kHookshot, kWellChest, false, ComboApConsole::kHintFound)).found);
    CHECK(!ParseOne(StoredHint(kSelf, kZelda, kHookshot, kWellChest, false, ComboApConsole::kHintPriority)).found);
}

void TestAnEntranceIsKept() {
    json stored = StoredHint(kSelf, kZelda, kHookshot, kWellChest);
    stored["entrance"] = "Kakariko Village -> Well";
    CHECK(ParseOne(stored).entrance == "Kakariko Village -> Well");
}

void TestUnknownIdsGetAReadableName() {
    const Hint hint = ParseOne(StoredHint(9, kSelf, 77, 88));
    CHECK(hint.receiverName == "Player 9");
    CHECK(hint.itemName == "Unknown item (ID:77)" && hint.locationName == "Unknown location (ID:88)");
}

void TestOnlyHintsThatInvolveUsAreListed() {
    const json stored =
        json::array({ StoredHint(kSelf, kZelda, kHookshot, kWellChest), StoredHint(kZelda, kSelf, kBow, kLakeChest),
                      StoredHint(kZelda, kImpa, kBow, kLakeChest) });
    const std::vector<Hint> hints = ParseHints(stored, FakeRoom());
    CHECK(hints.size() == 2);
    CHECK(hints[0].receiverIsSelf && hints[1].finderIsSelf);
}

void TestAMalformedEntryCostsOnlyItself() {
    json bad = StoredHint(kSelf, kZelda, kHookshot, kWellChest);
    bad["location"] = "not a number";
    const json stored =
        json::array({ 5, "text", json::object(), bad, StoredHint(kSelf, kZelda, kHookshot, kWellChest) });
    CHECK(ParseHints(stored, FakeRoom()).size() == 1);
    CHECK(ParseHints(json(), FakeRoom()).empty());
    CHECK(ParseHints(json::object(), FakeRoom()).empty());
}

void TestTextFromTheServerLosesItsControlCharacters() {
    class Hostile final : public ComboApConsole::NameSource {
      public:
        std::optional<std::string> PlayerName(int) const override {
            return std::string("Ev\x1b[31mil\x07");
        }
        std::optional<std::string> ItemName(int64_t, int) const override {
            return std::string("Item\r\nTwo");
        }
        std::optional<std::string> LocationName(int64_t, int) const override {
            return std::string("Place");
        }
        bool ConcernsSelf(int slot) const override {
            return slot == kSelf;
        }
    };
    Hint hint;
    CHECK(ParseHint(StoredHint(kSelf, kZelda, 1, 2), Hostile(), hint));
    CHECK(hint.finderName == "Evil" && hint.itemName == "ItemTwo");
}

// ---- wording ----

void TestTheThreeWaysAHintReads() {
    CHECK(HintText(ParseOne(StoredHint(kSelf, kZelda, kHookshot, kWellChest))) ==
          "Your Progressive Hookshot is at Kakariko Well Chest in Zelda's world");
    CHECK(HintText(ParseOne(StoredHint(kSelf, kSelf, kHookshot, kWellChest))) ==
          "Your Progressive Hookshot is at Kakariko Well Chest");
    CHECK(HintText(ParseOne(StoredHint(kZelda, kSelf, kBow, kLakeChest))) == "Zelda's Bow is at Lake Hylia Chest");
}

void TestAnEntranceIsAppendedToTheTrackerLine() {
    json stored = StoredHint(kSelf, kZelda, kHookshot, kWellChest);
    stored["entrance"] = "Well";
    CHECK(HintText(ParseOne(stored)) ==
          "Your Progressive Hookshot is at Kakariko Well Chest in Zelda's world (entrance: Well)");
}

void TestTheToastSplitsIntoPrefixMessageAndSuffix() {
    const auto toast = HintToast(ParseOne(StoredHint(kSelf, kZelda, kHookshot, kWellChest)));
    CHECK(toast.prefix == "Hint:");
    CHECK(toast.message == "Your Progressive Hookshot is at");
    CHECK(toast.suffix == "Kakariko Well Chest in Zelda's world");
}

void TestNamesInAToastAreSafeForTheGamesText() {
    // '^' is OoT's box break and a name can carry it; the games' fonts draw no non-ASCII.
    const auto toast = HintToast(ParseOne(StoredHint(kImpa, kSelf, kBow, kLakeChest)));
    CHECK(toast.message == "Impa's Bow is at");
    Hint odd = ParseOne(StoredHint(kZelda, kSelf, kBow, kLakeChest));
    odd.receiverName = "Zeld\xC3\xA4";
    CHECK(HintToast(odd).message == "Zeld?'s Bow is at");
}

void TestABurstShowsTheFirstFewAndCountsTheRest() {
    std::vector<Hint> fresh(5, ParseOne(StoredHint(kSelf, kZelda, kHookshot, kWellChest)));
    const auto toasts = PlanHintToasts(fresh);
    CHECK(toasts.size() == kMaxHintToastsPerBatch + 1);
    CHECK(toasts.back().message == "2 more new hints");
    CHECK(PlanHintToasts({}).empty());
    CHECK(PlanHintToasts({ fresh[0] }).size() == 1);
}

// ---- the book ----

std::vector<Hint> Listed(const std::vector<json>& stored) {
    json list = json::array();
    for (const json& hint : stored) {
        list.push_back(hint);
    }
    return ParseHints(list, FakeRoom());
}

void TestTheFirstListOfAConnectionIsNotNews() {
    HintBook book;
    CHECK(book.Replace(Listed({ StoredHint(kSelf, kZelda, kHookshot, kWellChest) })).empty());
    CHECK(book.Snapshot().size() == 1);
}

void TestANewOpenHintIsNewOnce() {
    HintBook book;
    book.Replace({});
    const auto fresh = book.Replace(Listed({ StoredHint(kSelf, kZelda, kHookshot, kWellChest) }));
    CHECK(fresh.size() == 1 && fresh[0].itemName == "Progressive Hookshot (OoT)");
    CHECK(book.Replace(Listed({ StoredHint(kSelf, kZelda, kHookshot, kWellChest) })).empty());
}

void TestAHintThatIsAlreadyFoundIsNeverNews() {
    HintBook book;
    book.Replace({});
    CHECK(book.Replace(Listed({ StoredHint(kSelf, kZelda, kHookshot, kWellChest, true) })).empty());
}

void TestFindingAHintedItemUpdatesTheEntryWithoutNews() {
    HintBook book;
    book.Replace(Listed({ StoredHint(kSelf, kZelda, kHookshot, kWellChest) }));
    CHECK(book.Replace(Listed({ StoredHint(kSelf, kZelda, kHookshot, kWellChest, true) })).empty());
    CHECK(book.Snapshot()[0].found);
}

void TestANewConnectionKeepsTheListButNothingInItIsNews() {
    HintBook book;
    book.Replace({});
    book.Replace(Listed({ StoredHint(kSelf, kZelda, kHookshot, kWellChest) }));
    book.BeginConnection();
    CHECK(book.Snapshot().size() == 1);
    CHECK(book.Replace(Listed({ StoredHint(kSelf, kZelda, kHookshot, kWellChest),
                                StoredHint(kZelda, kSelf, kBow, kLakeChest) }))
              .empty());
    CHECK(book.Snapshot().size() == 2);
}

void TestClearForgetsEverything() {
    HintBook book;
    book.Replace({});
    book.Replace(Listed({ StoredHint(kSelf, kZelda, kHookshot, kWellChest) }));
    const uint64_t before = book.Revision();
    book.Clear();
    CHECK(book.Snapshot().empty());
    CHECK(book.Revision() != before);
    CHECK(book.Replace(Listed({ StoredHint(kSelf, kZelda, kHookshot, kWellChest) })).empty()); // a baseline again
}

void TestTheRevisionChangesWithEveryList() {
    HintBook book;
    const uint64_t first = book.Revision();
    book.Replace({});
    CHECK(book.Revision() != first);
}

void TestOpenHintsComeFirstPriorityAhead() {
    HintBook book;
    book.Replace(Listed({ StoredHint(kSelf, kZelda, kHookshot, kWellChest, true),
                          StoredHint(kZelda, kSelf, kBow, kLakeChest, false, ComboApConsole::kHintNoPriority),
                          StoredHint(kSelf, kImpa, kBow, kLakeChest, false, ComboApConsole::kHintPriority) }));
    const auto shown = book.Snapshot();
    CHECK(shown.size() == 3);
    CHECK(shown[0].status == ComboApConsole::kHintPriority);
    CHECK(shown[1].status == ComboApConsole::kHintNoPriority);
    CHECK(shown[2].found);
}

} // namespace

int main() {
    TestAHintResolvesItsNamesAndWhoItConcerns();
    TestFoundComesFromTheFlagOrTheStatus();
    TestAnEntranceIsKept();
    TestUnknownIdsGetAReadableName();
    TestOnlyHintsThatInvolveUsAreListed();
    TestAMalformedEntryCostsOnlyItself();
    TestTextFromTheServerLosesItsControlCharacters();
    TestTheThreeWaysAHintReads();
    TestAnEntranceIsAppendedToTheTrackerLine();
    TestTheToastSplitsIntoPrefixMessageAndSuffix();
    TestNamesInAToastAreSafeForTheGamesText();
    TestABurstShowsTheFirstFewAndCountsTheRest();
    TestTheFirstListOfAConnectionIsNotNews();
    TestANewOpenHintIsNewOnce();
    TestAHintThatIsAlreadyFoundIsNeverNews();
    TestFindingAHintedItemUpdatesTheEntryWithoutNews();
    TestANewConnectionKeepsTheListButNothingInItIsNews();
    TestClearForgetsEverything();
    TestTheRevisionChangesWithEveryList();
    TestOpenHintsComeFirstPriorityAhead();
    if (ComboTest::gFailures != 0) {
        std::cerr << ComboTest::gFailures << " of " << ComboTest::gChecks << " checks failed\n";
        return 1;
    }
    std::cout << "all " << ComboTest::gChecks << " checks passed\n";
    return 0;
}
